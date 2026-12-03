# Endfield Watch Android Native（`libendfield_watch.so`）

[![Platform](https://img.shields.io/badge/Platform-Android%20arm64--v8a-3DDC84)](#编译指南)
[![Graphics](https://img.shields.io/badge/Graphics-Vulkan%201.1%20%2F%201.3-AC162C)](#核心特性)
[![Standard](https://img.shields.io/badge/C%2B%2B-C%2B%2B20-00599C)](#编译指南)
[![License](https://img.shields.io/badge/License-MIT-yellow.svg)](./LICENSE)
[![AI-Assisted](https://img.shields.io/badge/AI--Assisted-Code-8A2BE2)](#ai-辅助生成声明ai-assisted-notice)
[![Made by](https://img.shields.io/badge/Made%20by-Google%20Antigravity-ff69b4)](#ai-辅助生成声明ai-assisted-notice)
[![Tested on](https://img.shields.io/badge/Tested%20on-Legion%20Y700%20Gen%204-1f6feb)](#实验平台与兼容性重要)
[![Download](https://img.shields.io/badge/Download-libendfield__watch.so-2ea44f)](./jniLibs/arm64-v8a/libendfield_watch.so)

> 📦 **预编译库直链**：[`jniLibs/arm64-v8a/libendfield_watch.so`](./jniLibs/arm64-v8a/libendfield_watch.so) — 3.10 MB（3,251,792 字节），SHA256 `B5E9D84D…BB61A3`，单文件即插即用。

> 🤖 **本仓库由 AI 辅助生成，由 Google Antigravity（谷歌反重力）制作。**
> 完整声明见 [AI 辅助生成声明](#ai-辅助生成声明ai-assisted-notice) 与 [NOTICE.md](./NOTICE.md)。

一个基于上游开源项目 **[DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD)** 移植重构的 Android 原生 Vulkan 动态库，用于在 Android arm64-v8a 设备上渲染《明日方舟：终末地》风格的 3D 终端（Watch）界面，面向高刷新率平板 / 手机的锁屏 HUD 场景。

已在 **Lenovo Legion Y700 Gen 4（Snapdragon 8 Elite / Adreno 830 / Android 16 / 165 Hz）** 上完成真机实测，稳定运行且无需 Root。

> ⚠️ **适配范围：本项目仅在联想拯救者 Y700 四代上完成实验性部署，未适配其他设备。** 换机型通常需要自行调整布局锚点、渲染缩放与交换链参数，详见 [实验平台与兼容性](#实验平台与兼容性重要)。

---

## 目录

- [核心特性](#核心特性)
- [实验平台与兼容性](#实验平台与兼容性重要)
- [目录结构](#目录结构)
- [开源资源与致谢](#开源资源与致谢open-source-attributions)
- [编译指南](#编译指南)
- [运行时资源说明](#运行时资源说明重要)
- [AI 辅助生成声明](#ai-辅助生成声明ai-assisted-notice)
- [版权与免责声明](#版权与免责声明)

---

## 核心特性

### 原生 Vulkan 渲染后端（`VkAndroidHost` + `SourceGraphics`）

- 通过 `VK_KHR_android_surface` 直接绑定 Android `Surface`（`ANativeWindow`），不经过 WebView 或 OpenGL 中转，无额外转换开销。
- 自适应 120 Hz–165 Hz 高刷新率渲染。
- 自动探测 GPU 硬件纹理压缩能力（`textureCompressionBC`）：支持的设备走硬件 BC1–BC7 解码；不支持时由开源解码库 **[iOrange/bcdec](https://github.com/iOrange/bcdec)** 在 CPU 侧软解为 `RGBA8`。

### 完整 3D 场景树与实时物理交互（`android_watch_jni.cpp`）

- 完整保留上游 Watch 3D 场景层级、骨骼与 UI 曲线动画、按钮微动、颜色状态机，以及陀螺仪 / 手势驱动的 3D 视差相机。
- 内置 3D 射线点击命中（Raycast Hit-Testing）、按钮按压阻尼弹簧（`TactileSpring`）与右侧菜单惯性阻尼滚动。

### 免重启的动态贴图槽位（`nativeRegisterTexture`）

Android Java / Kotlin 侧可将任意 `Canvas` 或 `Bitmap` 实时推送为 Vulkan GPU 纹理，直接覆写 3D 场景内的指定节点：

| 槽位 | 对应界面元素 |
| :--- | :--- |
| `desktop.center.clock` | 中央全息时钟、课表、电量盘、设置、歌词音浪、双页混音台、线性亮度台 |
| `desktop.lbtn.1` – `desktop.lbtn.3` | 左侧功能柱槽位 #2–#4（音量 / 亮度 / 手电筒） |
| `desktop.rbtn.0` – `desktop.rbtn.9` | 右侧工业按键阵（WLAN / 蓝牙 / 旋转 / 静音 / 网易云 / 课表 / 相机 / B站 / 设置 / VPN） |
| `desktop.top.icon.*`、`desktop.top.weather`、`desktop.top.battery` | 顶部弧形功能图标、双胶囊天气与电量条 |
| `desktop.banner.bg`、`desktop.banner.news`、`desktop.banner.prgs` | 右上通知轮播公告栏 |
| `desktop.profile.avatar`、`desktop.profile.background` | 左下多媒体卡片播放器 |

---

## 实验平台与兼容性（重要）

本项目的所有真机验证均在同一台设备上完成，**没有在其他任何机型上做过适配或测试**。

### 实验部署平台

| 项目 | 配置 |
| :--- | :--- |
| **设备** | 联想拯救者 Y700 四代（Lenovo Legion Y700 Gen 4，8.8 英寸平板） |
| **SoC / GPU** | 高通骁龙 8 Elite（Snapdragon 8 Elite）/ Adreno 830 |
| **系统** | Android 16（API 36） |
| **屏幕** | 165 Hz 高刷新率，原生高刷区间 120–165 Hz |
| **部署形态** | 锁屏 HUD 场景，无需 Root |
| **验证状态** | 实验性部署，长时间运行稳定 |

### 适配范围声明

> ⚠️ **本项目未适配其他设备。** 除联想拯救者 Y700 四代以外，任何机型、SoC、屏幕尺寸与系统版本均**未经测试**，不保证可用。

不同设备在以下方面存在差异，直接套用大概率出现显示错位、比例拉伸、错帧或渲染异常；若要在其他设备上运行，**需要自行调整并重新验证**：

| 需自行调整的项 | 说明 |
| :--- | :--- |
| **布局锚点与安全区** | `android_src/` 中的视口尺寸、边距常量，以及 `shellDir` 内的场景布局数据，需按目标设备的实际分辨率与长宽比重新计算 |
| **渲染缩放** | `upstream/core/render_scale.hpp` 与 `VkAndroidHost::resize()` 的缩放系数默认按 8.8 英寸 / 高 DPI 标定 |
| **纹理压缩能力** | 非 Adreno 或未暴露 `textureCompressionBC` 的设备会回退到 bcdec 软件解码，性能表现需自行实测 |
| **交换链与帧同步** | Present mode、图像数量与 120–165 Hz 的刷新率假设，需按设备实际能力调整 |
| **表面与输入通道** | 触摸、陀螺仪事件频率与 `Surface` 生命周期行为随 ROM / 厂商定制而异 |
| **系统版本** | 仅在 Android 16 上验证；较低版本可能缺少所需 Vulkan 扩展或行为不一致 |

> 换言之：**这是一个针对单一设备的实验性移植，不是通用库。** 在其他设备上使用属于自行改造，由此产生的问题与本项目无关。

---

## 目录结构

```text
endfield-watch-android-native/
├── android_src/                        # Android Vulkan + JNI 核心移植层（含详尽中文注释）
│   ├── android_watch_jni.cpp           # JNI 导出接口、动态贴图槽位挂载、3D 射线检测与滚动物理
│   ├── vk_source_graphics.hpp          # VkAndroidHost 接口（Vulkan 实例 / 设备 / 交换链 / 渲染通道）
│   ├── vk_source_graphics.cpp          # Vulkan 渲染管线、动态贴图上传、BC 软硬双解实现
│   ├── watch_material_presentation.hpp # 材质批次结构缓存与着色呈现接口
│   └── watch_material_presentation.cpp # 场景批次提交与主题强调色混合实现
├── upstream/                           # 上游可移植 C++20 Watch 引擎核心（源自 DDDuoDuo/EndfieldHUD）
│   ├── core/                           # 场景 / 相机 / 动画 / 布局 / shell_packet 解析 / uGUI 几何计算
│   └── native/                         # source_scene、source_graphics 与 iOrange/bcdec（bcdec.h）
├── java/                               # Android Java 侧 JNI 桥接类（含完整 Javadoc 注释）
│   └── com/y700/hudlock/poc/NativeWatchBridge.java
├── jniLibs/                            # 可直接复制进 Android 工程的预编译库（与 prebuilt/ 内容一致）
│   └── arm64-v8a/libendfield_watch.so
├── prebuilt/                           # 预编译产物归档（与 jniLibs/ 同一二进制）
│   └── arm64-v8a/libendfield_watch.so
├── CMakeLists.txt                      # 标准 Android NDK CMake 构建配置
├── build_native_so.ps1                 # Windows 一键编译 libendfield_watch.so 脚本
├── THIRD-PARTY-NOTICES.md              # 第三方组件清单、仓库链接与许可证声明
├── NOTICE.md                           # AI 辅助生成声明（由 Google Antigravity 制作）
├── README.md                           # 本文件
└── LICENSE                             # MIT License
```

---

## 开源资源与致谢（Open-Source Attributions）

本原生库及配套工程遵循各上游项目的开源协议，所使用的开源项目与仓库链接如下：

| 项目 | 仓库 | 许可证 | 在本项目中的用途 |
| :--- | :--- | :--- | :--- |
| **DDDuoDuo / EndfieldHUD** | https://github.com/DDDuoDuo/EndfieldHUD | MIT | 上游核心 C++20 Watch 场景树、布局、相机、骨骼与 UI 动画，以及 `shell_packet` 运行时（基于 commit `97cab14`） |
| **iOrange / bcdec** | https://github.com/iOrange/bcdec | MIT / The Unlicense | `v0.985` 零依赖 BC1–BC7 块压缩纹理软件解码器（`upstream/native/bcdec.h`），用于不支持硬件 BC 压缩的移动 GPU 回退解码 |
| **Unity-Technologies / uGUI** | https://github.com/Unity-Technologies/uGUI | MIT | `upstream/core/source_image_geometry.cpp` 中九宫格（Sliced）、平铺（Tiled）与扇形填充（Filled）图像几何算法的来源 |
| **KhronosGroup / Vulkan-Headers** | https://github.com/KhronosGroup/Vulkan-Headers | Apache-2.0 / MIT | Vulkan 1.1 / 1.3 及 `VK_KHR_android_surface` 头文件与规范 |
| **Android NDK** | https://github.com/android/ndk | Apache-2.0 | Android `arm64-v8a`（API 33+）LLVM / Clang C++20 工具链，以及 `libvulkan` / `libandroid` / `liblog` 原生运行时链接 |

> **配套锁屏 App 层使用、但不包含于 `.so` 二进制内的公共接口：**
> - 天气数据：[Open-Meteo](https://github.com/open-meteo/open-meteo)（公共开放气象 API）
> - 同步歌词：[LRCLIB](https://github.com/tranxuanthang/lrclib)（开源公共歌词数据库 API）

完整的第三方许可证文本请参阅 [THIRD-PARTY-NOTICES.md](./THIRD-PARTY-NOTICES.md)。

---

## 编译指南

### 环境要求

- **Android NDK r27 及以上**（默认测试版本 `27.1.12297006`）
- 目标 ABI：`arm64-v8a`；最低系统版本：API 33（Android 13）
- 设备需支持 **Vulkan 1.1+**

### 方式一：Windows PowerShell 一键编译

```powershell
# 自动查找 ANDROID_NDK_HOME，或回退到默认路径 C:\Android\Sdk\ndk\27.1.12297006
.\build_native_so.ps1

# 或手动指定 NDK 路径
.\build_native_so.ps1 -NdkRoot "D:\Android\Sdk\ndk\27.1.12297006"

# 清空中间产物后全量重编
.\build_native_so.ps1 -Clean
```

编译产物：`build/arm64-v8a/libendfield_watch.so`。

### 方式二：Android Gradle / CMake 集成

将 `CMakeLists.txt` 接入 `app/build.gradle` 的 `externalNativeBuild.cmake`；也可在命令行直接用 NDK 工具链文件配置编译：

```bash
cmake -B build-arm64 \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-33 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm64 --parallel
```

### 方式三：直接使用预编译库

1. 把 [`jniLibs/arm64-v8a/libendfield_watch.so`](./jniLibs/arm64-v8a/libendfield_watch.so) 整个 `arm64-v8a` 目录复制到 Android 工程的 `app/src/main/jniLibs/` 下（仓库里的 `jniLibs/` 就是按这个结构放的，可直接整体拖入）；
2. 将 [`java/com/y700/hudlock/poc/NativeWatchBridge.java`](./java/com/y700/hudlock/poc/NativeWatchBridge.java) 引入工程；
3. 通过 `NativeWatchBridge` 调用对应 JNI 接口。

> 仓库中 `jniLibs/` 与 `prebuilt/` 下的 `.so` 为**同一份二进制**（SHA256 一致），前者方便直接复制，后者作为归档。

> 该 `.so` 已静态链接 `libc++`，运行时只依赖 Android 系统库（`libvulkan.so`、`libandroid.so`、`liblog.so` 以及系统自带的 `libc` / `libm` / `libdl`），无需额外打包 `libc++_shared.so`。

---

## 运行时资源说明（重要）

为遵守版权规范，本公开仓库**不包含**任何从《明日方舟：终末地》游戏客户端提取的专有美术贴图、字体、语音或已编译的游戏专有着色器二进制文件。

调用 `NativeWatchBridge.nativeInit(surface, shellDir, spvDir)` 时，需自行准备以下两个目录：

| 参数 | 内容 |
| :--- | :--- |
| `shellDir` | 含 `catalog.ehscene` 与 `runtime-input/` 的 Watch 场景数据包（合法获取方式请参阅上游项目 [DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD) 的说明） |
| `spvDir` | 与 `shellDir` 材质声明对应的 SPIR-V（`.spv`）顶点 / 片元着色器目录 |

---

## AI 辅助生成声明（AI-Assisted Notice）

> **本仓库内容由 AI 辅助生成（AI-Assisted），由 Google Antigravity（谷歌反重力）制作。**

| 项目 | 说明 |
| :--- | :--- |
| **生成方式** | AI 辅助生成 —— 代码移植、中文技术注释、CMake 构建配置、文档撰写与开源合规清单均在 AI 辅助下完成 |
| **制作方** | **Google Antigravity**（Google 的 AI 编程 IDE，中文通称「反重力」，基于 Gemini 3） |
| **人类参与** | 需求定义、架构决策、真机联调与最终审阅发布 |
| **适用范围** | `android_src/`、`java/`、`upstream/` 中的移植与注释、`CMakeLists.txt`、`build_native_so.ps1`、`README.md`、`NOTICE.md`、`THIRD-PARTY-NOTICES.md` 及 Git 提交信息 |

**条款要点：**

1. 本项目属于 **AI 辅助生成内容**，AI 参与了源码移植、注释撰写、构建脚本与文档生成；最终由人类审阅并负责发布。
2. AI 生成部分**不改变**上游项目（[DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD) 等）原有的开源许可证与署名要求，详见 [THIRD-PARTY-NOTICES.md](./THIRD-PARTY-NOTICES.md)。
3. AI 生成代码可能存在未被发现的缺陷、平台差异或与上游实现的行为偏差，**使用前请自行评估与测试**。本项目按 MIT 协议「按原样（AS IS）」提供，不附带任何明示或暗示担保。
4. 引用、转载或二次分发本仓库内容时，请一并保留 **AI 辅助生成** 与 **「由 Google Antigravity 制作」** 两项标识。
5. Git 提交作者为**本仓库维护者**；AI 参与情况记录在每条提交信息的 `AI-Assisted: true` 与 `Assisted-by: Google Antigravity` 尾注中。

---

## 版权与免责声明

- 本仓库原创的 Android Vulkan / JNI 移植代码及上游核心代码均以 **MIT License** 开源。
- 本仓库代码与文档为 **AI 辅助生成**，由 **Google Antigravity（谷歌反重力）** 制作，使用前请自行评估与测试。
- **本项目仅在联想拯救者 Y700 四代上完成实验性部署，未适配其他设备。** 其他机型需自行调整并重新验证，由此产生的后果由使用者自行承担。
- 《明日方舟》（Arknights）、《明日方舟：终末地》（Arknights: Endfield）及相关商标、角色、美术资产与音频版权归 **鹰角网络（HYPERGRYPH）** 及其各自权利人所有。本项目为非官方粉丝技术研究与学习移植项目，与鹰角网络无任何关联，亦未获其授权或背书。

---

<div align="center">

**🤖 AI 辅助生成 · 由 Google Antigravity 制作**

</div>
