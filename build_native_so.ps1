<#
.SYNOPSIS
    使用 Android NDK r27+ 一键编译 Android arm64-v8a 原生库 libendfield_watch.so。
.DESCRIPTION
    将上游 DDDuoDuo/EndfieldHUD 的可移植 C++20 Watch 引擎与本项目的 Android Vulkan 1.3 + JNI
    后端共同编译，并静态链接 libc++（-static-libstdc++），输出无需额外打包 libc++_shared.so 的
    libendfield_watch.so。
.PARAMETER NdkRoot
    Android NDK 安装目录（默认依次尝试 $env:ANDROID_NDK_HOME 与 C:\Android\Sdk\ndk\27.1.12297006）。
.PARAMETER Clean
    传入 -Clean 时清空中间目标文件并全量重新编译。
.EXAMPLE
    .\build_native_so.ps1 -Clean
#>
param(
    [string]$NdkRoot = "",
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'

# 解析仓库根目录与各源码/输出路径（全部基于脚本位置，支持克隆到任意目录后编译）
$repoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$src      = Join-Path $repoRoot "upstream"
$andSrc   = Join-Path $repoRoot "android_src"
$objDir   = Join-Path $repoRoot "build\obj_arm64"
$outDir   = Join-Path $repoRoot "build\arm64-v8a"
$outSo    = Join-Path $outDir   "libendfield_watch.so"

# 自动定位 Android NDK 根目录
if ([string]::IsNullOrWhiteSpace($NdkRoot)) {
    if (-not [string]::IsNullOrWhiteSpace($env:ANDROID_NDK_HOME)) {
        $NdkRoot = $env:ANDROID_NDK_HOME
    }
    else {
        $NdkRoot = "C:\Android\Sdk\ndk\27.1.12297006"
    }
}

$cxx = Join-Path $NdkRoot "toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android33-clang++.cmd"
if (-not (Test-Path $cxx)) {
    throw "未找到 Android NDK ARM64 Clang++ 编译器：$cxx`n请通过 -NdkRoot 参数或 ANDROID_NDK_HOME 环境变量指定 NDK r27+ 路径。"
}

if ($Clean -and (Test-Path $objDir)) {
    Remove-Item -Recurse -Force $objDir
}
New-Item -ItemType Directory -Force -Path $objDir, $outDir | Out-Null

# 需要编入 libendfield_watch.so 的 22 个 C++20 翻译单元：
#   - 前 19 个：上游 DDDuoDuo/EndfieldHUD 可移植的 Watch 场景 / 动画 / 布局 / 相机核心
#   - 后  3 个：本项目 Android Vulkan 渲染器、材质呈现器与 JNI 入口
$cpps = @(
    "$src\core\data\json.cpp",
    "$src\core\data\sha256.cpp",
    "$src\core\data\file_io.cpp",
    "$src\core\scene.cpp",
    "$src\core\motion.cpp",
    "$src\core\shell_packet.cpp",
    "$src\core\source_camera.cpp",
    "$src\core\source_color.cpp",
    "$src\core\source_selectable_color.cpp",
    "$src\core\source_layout.cpp",
    "$src\core\source_canvas.cpp",
    "$src\core\source_image_geometry.cpp",
    "$src\core\source_animation.cpp",
    "$src\core\source_animation_binary.cpp",
    "$src\core\source_button_motion.cpp",
    "$src\core\source_watch_layout.cpp",
    "$src\core\source_watch_frame.cpp",
    "$src\core\watch_runtime_input.cpp",
    "$src\native\source_scene.cpp",
    "$andSrc\watch_material_presentation.cpp",
    "$andSrc\vk_source_graphics.cpp",
    "$andSrc\android_watch_jni.cpp"
)

# 编译器的告警输出走 stderr，若保持 ErrorActionPreference = Stop 会被误判为致命错误，
# 因此编译 / 链接阶段临时降为 Continue，仅以退出码判定成败。
$ErrorActionPreference = 'Continue'

function Invoke-Compiler {
    param([string[]]$Arguments, [string]$Stage)
    & $cxx @Arguments 2>&1 | ForEach-Object {
        if ($_ -is [System.Management.Automation.ErrorRecord]) {
            Write-Host "    $($_.Exception.Message)"
        }
        else {
            Write-Host "    $_"
        }
    }
    if ($LASTEXITCODE -ne 0) {
        throw "$Stage 失败（退出码 $LASTEXITCODE）"
    }
}

# 增量编译各翻译单元为位置无关目标文件（.o）
$objs = @()
foreach ($f in $cpps) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($f)
    $o = Join-Path $objDir "$name.o"
    $objs += $o
    if ((Test-Path $o) -and ((Get-Item $o).LastWriteTime -gt (Get-Item $f).LastWriteTime)) {
        continue
    }
    Write-Host "[CC] $name.cpp"
    Invoke-Compiler -Stage "编译 $name.cpp" -Arguments @(
        '-std=c++20', '-O2', '-fPIC', '-Wall',
        '-Wno-unused-function', '-Wno-misleading-indentation',
        '-I', $src, '-I', $andSrc,
        '-c', $f, '-o', $o
    )
}

# 链接最终 arm64-v8a 动态共享库（静态链接 libc++，仅依赖系统内置 libvulkan / libandroid / liblog）
Write-Host "[LINK] libendfield_watch.so (arm64-v8a, Vulkan 1.3) ..."
Invoke-Compiler -Stage "链接 libendfield_watch.so" -Arguments (@(
    '-shared', '-Wl,-soname,libendfield_watch.so', '-Wl,--no-undefined',
    '-o', $outSo
) + $objs + @('-lvulkan', '-landroid', '-llog', '-static-libstdc++'))

$ErrorActionPreference = 'Stop'
Write-Host "[OK] 输出完成：$outSo ($((Get-Item $outSo).Length) bytes)"
