# ==============================================================================
# Endfield Watch Android Native Engine (libendfield_watch.so) - CMakeLists.txt
# ------------------------------------------------------------------------------
# 目标架构: Android arm64-v8a (API 33+, C++20, Vulkan 1.1/1.3)
# 上游核心: https://github.com/DDDuoDuo/EndfieldHUD (MIT)
# BC 解码 : https://github.com/iOrange/bcdec (MIT / Unlicense)
# ==============================================================================

cmake_minimum_required(VERSION 3.22)
project(endfield_watch_android LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 上游可移植 C++20 Watch 引擎核心源文件（剔除 Windows/macOS 平台专属桌面代码）
set(UPSTREAM_CORE_SOURCES
    upstream/core/data/json.cpp
    upstream/core/data/sha256.cpp
    upstream/core/data/file_io.cpp
    upstream/core/scene.cpp
    upstream/core/motion.cpp
    upstream/core/shell_packet.cpp
    upstream/core/source_camera.cpp
    upstream/core/source_color.cpp
    upstream/core/source_selectable_color.cpp
    upstream/core/source_layout.cpp
    upstream/core/source_canvas.cpp
    upstream/core/source_image_geometry.cpp
    upstream/core/source_animation.cpp
    upstream/core/source_animation_binary.cpp
    upstream/core/source_button_motion.cpp
    upstream/core/source_watch_layout.cpp
    upstream/core/source_watch_frame.cpp
    upstream/core/watch_runtime_input.cpp
    upstream/native/source_scene.cpp
)

# Android Vulkan + JNI 移植层核心源文件
set(ANDROID_PORT_SOURCES
    android_src/watch_material_presentation.cpp
    android_src/vk_source_graphics.cpp
    android_src/android_watch_jni.cpp
)

# 生成动态共享库 libendfield_watch.so
add_library(endfield_watch SHARED
    ${UPSTREAM_CORE_SOURCES}
    ${ANDROID_PORT_SOURCES}
)

# 头文件检索路径：上游 core/native 与 Android Vulkan 移植目录
target_include_directories(endfield_watch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/upstream
    ${CMAKE_CURRENT_SOURCE_DIR}/android_src
)

# 编译优化与告警策略（保持与手工 NDK 编译脚本一致）
target_compile_options(endfield_watch PRIVATE
    -O2
    -fPIC
    -Wall
    -Wno-unused-function
    -Wno-misleading-indentation
)

# 查找并链接 Android 系统原生库（Vulkan / ANativeWindow / Logcat）
find_library(VULKAN_LIB vulkan REQUIRED)
find_library(ANDROID_LIB android REQUIRED)
find_library(LOG_LIB log REQUIRED)

target_link_libraries(endfield_watch PRIVATE
    ${VULKAN_LIB}
    ${ANDROID_LIB}
    ${LOG_LIB}
)

# 强制检查未定义符号并静态链接 C++ 标准库，确保单 .so 可直接部署免依赖 libc++_shared.so
target_link_options(endfield_watch PRIVATE
    -Wl,--no-undefined
    -static-libstdc++
)
