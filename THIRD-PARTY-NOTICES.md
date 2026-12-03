# Third-Party Notices & Open-Source Attributions

> **AI-Assisted Notice —** This repository, together with its porting code, comments, build scripts and documentation, is **AI-assisted generated (AI 辅助生成)** and produced by **Google Antigravity** (谷歌反重力). The generated portions do not alter any upstream license or attribution requirement reproduced below. See [README.md](./README.md#ai-辅助生成声明ai-assisted-notice) and [NOTICE.md](./NOTICE.md).

> **Intellectual Property Notice —** *Arknights*, *Arknights: Endfield*, and their artwork, UI designs, audio, branding and extracted game resources belong to **HYPERGRYPH** and their respective rights holders. None of those assets are included in this repository; they are expressly excluded from the MIT License. This is an unofficial fan technical project and is neither affiliated with nor endorsed by HYPERGRYPH.

`endfield-watch-android-native`（`libendfield_watch.so`）incorporates, builds upon, or references the following open-source components. Each component retains its own copyright and license terms, reproduced in full below where required.

## Summary

| # | Component | License | Role |
| :-: | :--- | :--- | :--- |
| 1 | EndfieldHUD (DDDuoDuo) | MIT | Upstream C++20 Watch engine core |
| 2 | bcdec (iOrange) | MIT / The Unlicense | BC1–BC7 software texture decoder |
| 3 | Unity uGUI | MIT | 9-slice / tiled / radial-fill geometry reference |
| 4 | Vulkan-Headers (Khronos) + Android NDK | Apache-2.0 / MIT | Headers and toolchain |
| 5 | Open-Meteo / LRCLIB | Public APIs | Used by the companion app only |

---

## 1. EndfieldHUD — Upstream C++20 Watch Engine Core

- **Repository:** https://github.com/DDDuoDuo/EndfieldHUD
- **Author:** DDDuoDuo
- **Reference commit:** `97cab1497e3993d2f5018717448073e977ce1e69`
- **License:** MIT License
- **Files used:** `upstream/core/**`, `upstream/native/source_scene.*`, `upstream/native/source_graphics.hpp`, `upstream/native/watch_presentation.*`, `upstream/native/renderer.hpp`, `upstream/native/layer_*.hpp`
- **Modifications:** Ported to Android arm64-v8a with NDK r27 and Vulkan 1.1/1.3 — see `android_src/vk_source_graphics.*`, `android_src/android_watch_jni.cpp` and `android_src/watch_material_presentation.*`, which add dynamic Canvas/RGBA texture injection slots, touch raycast hit-testing, tactile spring physics and damped inertial scrolling.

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

## 2. bcdec — BC1–BC7 Block Compression Software Decoder

- **Repository:** https://github.com/iOrange/bcdec
- **Author:** Sergii "iOrange" Kudlai, with optimizations by Aras Pranckevičius (`@aras-p`) and Michael Schmidt (`@RunDevelopment`)
- **Version:** `v0.985`
- **License:** dual-licensed under the MIT License or The Unlicense
- **Files used:** `upstream/native/bcdec.h`, included by `android_src/vk_source_graphics.cpp`
- **Purpose:** zero-dependency software decompression fallback for BC1/BC2/BC3/BC4/BC5/BC6H/BC7 textures on mobile Vulkan GPUs that do not expose native `textureCompressionBC`.

```text
MIT License (option A) / The Unlicense (option B)
Copyright (c) 2022 Sergii "iOrange" Kudlai

The full license texts are preserved verbatim at the end of
upstream/native/bcdec.h.
```

---

## 3. Unity uGUI — Image Geometry Reference

- **Repository:** https://github.com/Unity-Technologies/uGUI
- **Author:** Unity Technologies
- **License:** MIT License (identical wording to the MIT text reproduced in Section 1)
- **Files related:** `upstream/core/source_image_geometry.cpp`, inherited through `DDDuoDuo/EndfieldHUD`
- **Purpose:** reference geometry math for sliced (9-slice), tiled and radial-filled UI sprites.

---

## 4. Khronos Vulkan-Headers and the Android NDK

- **Vulkan-Headers:** https://github.com/KhronosGroup/Vulkan-Headers — Apache-2.0 (with an MIT-licensed header subset)
- **Android NDK:** https://github.com/android/ndk — Apache-2.0
- **Purpose:** supplied by the Android NDK toolchain (`<vulkan/vulkan.h>`, `<vulkan/vulkan_android.h>`, `<android/native_window_jni.h>`, `<android/log.h>`, `<jni.h>`) to compile the library and dynamically link against the system `libvulkan.so`, `libandroid.so` and `liblog.so`.
- **Note:** no Vulkan loader, ICD, or NDK runtime component is redistributed in this repository; only headers and the compiler/runtime linkage are used.

---

## 5. Companion App Public APIs (Informational)

The companion Android lockscreen application, which lives outside this `.so` binary, integrates the following open/public services:

- **Open-Meteo** — https://github.com/open-meteo/open-meteo — public weather forecast API
- **LRCLIB** — https://github.com/tranxuanthang/lrclib — public synced-lyrics API

Neither service is linked into `libendfield_watch.so`.
