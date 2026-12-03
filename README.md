# Endfield Watch Android Native (`libendfield_watch.so`)

[![Platform](https://img.shields.io/badge/Platform-Android%20arm64--v8a-3DDC84)](#)
[![Graphics](https://img.shields.io/badge/Graphics-Vulkan%201.1%20%2F%201.3-AC162C)](#)
[![Standard](https://img.shields.io/badge/C%2B%2B-C%2B%2B20-00599C)](#)
[![License](https://img.shields.io/badge/License-MIT-yellow.svg)](./LICENSE)
[![AI-Assisted](https://img.shields.io/badge/AI-Assisted%20Code-8A2BE2)](#ai-辅助生成声明ai-assisted-notice)
[![Made by](https://img.shields.io/badge/Made%20by-Google%20Antigravity-ff69b4)](#ai-辅助生成声明ai-assisted-notice)

> 🤖 **AI 辅助生成（AI-Assisted）** ｜ 由 **Google Antigravity（谷歌反重力）** 制作 · 详见文末 [AI 辅助生成声明](#ai-辅助生成声明ai-assisted-notice)

基于上游开源项目 **[DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD)** 移植重构的 **Android ARM64 原生 Vulkan 3D 终末地终端（Watch）渲染引擎动态库**（`libendfield_watch.so`），专为高刷平板/手机锁屏 HUD 场景打造（已在 **Lenovo Legion Y700 Gen 4 / Snapdragon 8 Elite / Adreno 830 / Android 16 / 165Hz** 真机实测稳定运行，免 Root）。

---

## 核心特性

- **原生 Vulkan 渲染后端（`VkAndroidHost` + `SourceGraphics`）**：
  - 通过 `VK_KHR_android_surface` 直接绑定 Android `Surface`（`ANativeWindow`），零 WebView / OpenGL 转换开销，原生支持 120Hz–165Hz 高刷自适应渲染。
  - 自动检测 GPU 硬件纹理压缩能力（`textureCompressionBC`）：支持时走硬件 BC1–BC7，不支持时通过开源解码库 **[iOrange/bcdec](https://github.com/iOrange/bcdec)** 自动 CPU 软解至 `RGBA8`。
- **完整 3D 场景树与实时物理交互（`android_watch_jni.cpp`）**：
  - 完整保留上游 Watch 3D 场景层级、骨骼/UI 曲线动画、按钮微动、颜色状态机与陀螺仪/手势 3D 视差相机。
  - 内置 3D 射线点击命中（Raycast Hit-Testing）、按钮按压阻尼弹簧（`TactileSpring`）、右侧菜单惯性阻尼滚动。
- **零重启热更新动态贴图槽位（`nativeRegisterTexture`）**：
  - Android Java/Kotlin 侧可将任意 Canvas / Bitmap 实时推送为 Vulkan GPU 纹理，无缝覆写 3D 场景内的指定节点：
    - `desktop.center.clock`：中央全息时钟 / 课表 / 电量盘 / 设置 / 歌词音浪 / 双页混音台 / 线性亮度台
    - `desktop.lbtn.1` ~ `desktop.lbtn.3`：左侧四格功能柱槽位 #2~#4（音量 / 亮度 / 手电筒）
    - `desktop.rbtn.0` ~ `desktop.rbtn.9`：右侧工业按键阵（WLAN / 蓝牙 / 旋转 / 静音 / 网易云 / 课表 / 相机 / B站 / 设置 / VPN）
    - `desktop.top.icon.*` / `desktop.top.weather` / `desktop.top.battery`：顶部弧形功能图标、双胶囊天气与电量条
    - `desktop.banner.bg` / `desktop.banner.news` / `desktop.banner.prgs`：右上通知轮播公告栏
    - `desktop.profile.avatar` / `desktop.profile.background`：左下多媒体切牌播放器卡片

---

## 目录结构

```text
endfield-watch-android-native/
├── android_src/                        # Android Vulkan + JNI 核心移植层（已附详尽中文注释）
│   ├── android_watch_jni.cpp           # JNI 导出接口、动态贴图槽位挂载、3D 射线检测与滚动物理
│   ├── vk_source_graphics.hpp          # VkAndroidHost（Vulkan 实例/设备/交换链/渲染通道）接口
│   ├── vk_source_graphics.cpp          # Vulkan 渲染管线、动态贴图上传、BC 软硬双解实现
│   ├── watch_material_presentation.hpp # 材质批次结构缓存与着色呈现接口
│   └── watch_material_presentation.cpp # 场景批次提交与主题强调色混合实现
├── upstream/                           # 上游可移植 C++20 Watch 引擎核心（源自 DDDuoDuo/EndfieldHUD）
│   ├── core/                           # 场景/相机/动画/布局/shell_packet 解析/uGUI 几何计算
│   └── native/                         # source_scene、source_graphics 与 iOrange/bcdec (bcdec.h)
├── java/                               # Android Java 侧 JNI 桥接类（附完整 Javadoc 注释）
│   └── com/y700/hudlock/poc/NativeWatchBridge.java
├── prebuilt/                           # 预编译产物（可直接放入 app/src/main/jniLibs/）
│   └── arm64-v8a/libendfield_watch.so
├── CMakeLists.txt                      # 标准 Android NDK CMake 构建配置
├── build_native_so.ps1                 # Windows 一键编译 libendfield_watch.so 脚本
├── THIRD-PARTY-NOTICES.md              # 完整开源组件清单、仓库链接与许可证声明
├── NOTICE.md                           # AI 辅助生成声明（由 Google Antigravity 制作）
└── LICENSE                             # MIT License
```

---

## 开源资源与致谢（Open-Source Attributions）

本原生库及配套工程严格遵守各上游开源协议，所使用或参考的开源项目及仓库链接如下：

| 项目名称 | 仓库链接 | 开源协议 | 在本项目中的用途 |
| :--- | :--- | :--- | :--- |
| **DDDuoDuo / EndfieldHUD** | https://github.com/DDDuoDuo/EndfieldHUD | MIT License | 上游核心 C++20 Watch 场景树、布局、相机、骨骼/UI 动画与 `shell_packet` 运行时（基于 commit `97cab14`） |
| **iOrange / bcdec** | https://github.com/iOrange/bcdec | MIT / The Unlicense | `v0.985` 零依赖 BC1–BC7 块压缩纹理软件解码器（`upstream/native/bcdec.h`），用于不支持硬件 BC 压缩的移动 GPU 回退解码 |
| **Unity-Technologies / uGUI** | https://github.com/Unity-Technologies/uGUI | MIT License | `upstream/core/source_image_geometry.cpp` 中九宫格（Sliced）、平铺（Tiled）及扇形填充（Filled）图像几何算法来源 |
| **KhronosGroup / Vulkan-Headers** | https://github.com/KhronosGroup/Vulkan-Headers | Apache-2.0 / MIT | Vulkan 1.1 / 1.3 及 `VK_KHR_android_surface` 原生图形 API 头文件与规范 |
| **Android NDK (`android/ndk`)** | https://github.com/android/ndk | Apache-2.0 | Android `arm64-v8a`（API 33+）LLVM/Clang C++20 工具链、`libvulkan` / `libandroid` / `liblog` 原生运行时链接 |

> **配套 Android 锁屏 App 层额外使用的公共开源接口说明**（不包含于 `.so` 二进制内）：
> - 天气数据：[Open-Meteo](https://github.com/open-meteo/open-meteo)（公共开放气象 API）
> - 同步歌词：[LRCLIB](https://github.com/tranxuanthang/lrclib)（开源公共歌词数据库 API）

完整第三方许可证文本请参阅 [THIRD-PARTY-NOTICES.md](./THIRD-PARTY-NOTICES.md)。

---

## 编译指南

### 环境要求
- **Android NDK r27+**（默认测试版本：`27.1.12297006`，Target API ≥ 33，`arm64-v8a`）
- **Vulkan 1.1+ 支持设备**（Android 13 / SDK 33 及以上）

### 方式一：Windows PowerShell 一键编译
```powershell
# 自动查找 ANDROID_NDK_HOME 或默认 C:\Android\Sdk\ndk\27.1.12297006
.\build_native_so.ps1

# 或手动指定 NDK 路径
.\build_native_so.ps1 -NdkRoot "D:\Android\Sdk\ndk\27.1.12297006"
```
编译产物位于 `build/arm64-v8a/libendfield_watch.so`。

### 方式二：Android Gradle / CMake 集成
将 `CMakeLists.txt` 接入 `app/build.gradle` 的 `externalNativeBuild.cmake`，或在命令行使用 Android NDK 工具链文件直接配置编译：
```bash
cmake -B build-arm64 \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-33 \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm64 --parallel
```

### 方式三：直接使用预编译 `.so`
将 `prebuilt/arm64-v8a/libendfield_watch.so` 复制到 Android 工程的 `app/src/main/jniLibs/arm64-v8a/` 目录，并引入 `java/com/y700/hudlock/poc/NativeWatchBridge.java` 即可通过 JNI 调用。

---

## 运行时资源说明（重要）

为遵守版权规范，本公开代码仓库 **不包含** 任何从《明日方舟：终末地》游戏客户端提取的专有美术贴图、字体、语音或已编译的游戏专有着色器二进制文件。

在调用 `NativeWatchBridge.nativeInit(surface, shellDir, spvDir)` 时，需要自行准备以下两个目录：
- `shellDir`：包含 `catalog.ehscene` 与 `runtime-input/` 的 Watch 场景数据包（可参阅上游项目 [DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD) 说明合法提取）。
- `spvDir`：与 `shellDir` 材质声明对应的 SPIR-V（`.spv`）顶点/片元着色器目录。

---

## AI 辅助生成声明（AI-Assisted Notice）

> **本仓库内容由 AI 辅助生成，由「Google Antigravity（谷歌反重力）」制作。**

| 项目 | 说明 |
| :--- | :--- |
| **生成方式** | **AI 辅助生成（AI-Assisted Generation）** —— 代码迁移、中文技术注释、CMake 构建配置、文档与开源合规清单均在 AI 辅助下完成 |
| **制作方** | **Google Antigravity**（谷歌官方 AI 编程 IDE，中文俗称「反重力」，基于 Gemini 3） |
| **人类参与** | 需求定义、架构决策、真机联调与最终审阅 |
| **适用范围** | `android_src/` 下的移植层、`CMakeLists.txt`、`build_native_so.ps1`、`README.md`、`THIRD-PARTY-NOTICES.md` 及 Git 提交信息 |

**声明要点：**

1. 本项目属于 **AI 辅助生成内容（AI-assisted content）**，AI 参与了源码移植、注释撰写、构建脚本与文档的生成，最终由人类审阅并负责发布。
2. AI 生成部分不改变上游项目（[DDDuoDuo/EndfieldHUD](https://github.com/DDDuoDuo/EndfieldHUD) 等）原有的开源许可证与署名要求，详见 [THIRD-PARTY-NOTICES.md](./THIRD-PARTY-NOTICES.md)。
3. AI 生成代码可能存在未被发现的缺陷、平台差异或与上游实现的行为偏差，**请在使用前自行评估与测试**；本项目按 MIT 协议「按原样（AS IS）」提供，不附带任何明示或暗示担保。
4. 引用、转载或二次分发本仓库内容时，请一并保留本条 **AI 辅助生成** 与 **「由 Google Antigravity 制作」** 的标识。

---

## 版权与免责声明

- 本仓库原创 Android Vulkan/JNI 移植代码及上游核心代码采用 **MIT License** 开源。
- 本仓库代码与文档为 **AI 辅助生成（AI-Assisted）**，由 **Google Antigravity（谷歌反重力）** 制作，使用前请自行评估与测试。
- 《明日方舟》（Arknights）、《明日方舟：终末地》（Arknights: Endfield）及其相关商标、角色、美术资产与音频版权归 **鹰角网络（HYPERGRYPH）** 及其各自权利人所有。本项目为非官方粉丝技术研究与学习移植项目，与鹰角网络无任何关联或授权背书。

---

<div align="center">

**🤖 AI 辅助生成 · 由 Google Antigravity（谷歌反重力）制作**

</div>

