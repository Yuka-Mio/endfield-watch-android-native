# Third-Party Notices & Open-Source Attributions

> **AI-Assisted Notice:** This repository and its derived porting code, comments, build scripts and documentation are **AI-assisted generated (AI 辅助生成)** and are produced by **Google Antigravity（谷歌反重力）**. The generated portions do not alter the upstream licenses or attribution requirements reproduced below. See [README.md](./README.md#ai-辅助生成声明ai-assisted-notice).

`endfield-watch-android-native` (`libendfield_watch.so`) incorporates or builds upon the following open-source software components. Each component retains its own copyright and license terms reproduced below.

> **Intellectual Property Notice:** *Arknights*, *Arknights: Endfield*, their artwork, UI designs, audio, branding, and extracted game resources belong to **HYPERGRYPH** and their respective owners. They are **not** included in this repository and are excluded from the MIT License. This is an unofficial fan technical port and is not affiliated with or endorsed by HYPERGRYPH.

---

## 1. EndfieldHUD (Upstream C++20 Watch Engine Core)

- **Repository:** https://github.com/DDDuoDuo/EndfieldHUD
- **Author:** DDDuoDuo
- **Reference Commit:** `97cab1497e3993d2f5018717448073e977ce1e69`
- **License:** MIT License
- **Files Used:** `upstream/core/**`, `upstream/native/source_scene.*`, `upstream/native/source_graphics.hpp`, `upstream/native/watch_presentation.*`, `upstream/native/renderer.hpp`, `upstream/native/layer_*.hpp`
- **Modifications:** Ported for Android ARM64 NDK r27 + Vulkan 1.1/1.3 (`android_src/vk_source_graphics.*`, `android_src/android_watch_jni.cpp`, `android_src/watch_material_presentation.*`) with dynamic Canvas/RGBA texture injection slots, touch raycast, tactile spring physics, and damped inertial scrolling.

```text
MIT License

Copyright (c) DDDuoDuo (EndfieldHUD)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## 2. bcdec (BC1–BC7 Block Compression Software Decoder)

- **Repository:** https://github.com/iOrange/bcdec
- **Author:** Sergii "iOrange" Kudlai (with optimizations by Aras Pranckevicius `@aras-p` and Michael Schmidt `@RunDevelopment`)
- **Version:** `v0.985`
- **License:** Dual-licensed under MIT License or The Unlicense
- **Files Used:** `upstream/native/bcdec.h` (included in `android_src/vk_source_graphics.cpp`)
- **Purpose:** Zero-dependency software decompression fallback for BC1/BC2/BC3/BC4/BC5/BC6H/BC7 textures on mobile Vulkan GPUs without native `textureCompressionBC`.

```text
MIT License (Alternative A) / The Unlicense (Alternative B)
Copyright (c) 2022 Sergii "iOrange" Kudlai
Full license text is preserved verbatim at the end of upstream/native/bcdec.h.
```

---

## 3. Unity uGUI (Image Geometry Reference)

- **Repository:** https://github.com/Unity-Technologies/uGUI
- **Author:** Unity Technologies
- **License:** MIT License
- **Files Related:** `upstream/core/source_image_geometry.cpp` (via `DDDuoDuo/EndfieldHUD`)
- **Purpose:** Reference geometry math for sliced (9-slice), tiled, and radial-filled UI sprites.

---

## 4. Khronos Vulkan Headers & Android NDK

- **Vulkan-Headers Repository:** https://github.com/KhronosGroup/Vulkan-Headers (Apache-2.0 / MIT)
- **Android NDK Repository:** https://github.com/android/ndk (Apache-2.0)
- **Purpose:** Provided by the Android NDK toolchain (`<vulkan/vulkan.h>`, `<vulkan/vulkan_android.h>`, `<android/native_window_jni.h>`, `<android/log.h>`, `<jni.h>`) to compile and dynamically link against system `libvulkan.so`, `libandroid.so`, and `liblog.so`.

---

## 5. Companion Android App Public Open-Source APIs (Informational)

The companion lockscreen Android application (outside this `.so` binary) integrates the following open-source/public services:
- **Open-Meteo** — https://github.com/open-meteo/open-meteo (Public weather forecast API)
- **LRCLIB** — https://github.com/tranxuanthang/lrclib (Public synced lyrics API)
