# OSS Landscape, Licensing, and CI Research

Research date: 2026-12-07. Target: closed-source commercial C++/Qt 6 professional NLE. Development happens on Windows (MSVC), and the final target is macOS on Apple Silicon.

**Legend**
- **[V]**: verified against a primary source (official docs, upstream repo, or license file) on the research date. The URL is given.
- **[I]**: inference, background knowledge, or community-reported. Confirm it before relying on it.

> This is not legal advice. The licensing and patent sections summarize public terms so engineering can make decisions. Get counsel to review before shipping.

---

## A. Architecture comparison

### A.1 Summary table

| Project | License | Engine / role | Timeline model | Time representation | Render / GPU path | Project format | Windows toolchain |
|---|---|---|---|---|---|---|---|
| **MLT Framework** 7.43 | LGPL-2.1 core, many GPL modules [V] | C media framework with plugin "services" | producer / filter / transition / consumer; `playlist` (sequential), `multitrack`, `tractor` (combines tracks plus transitions) [V] | `mlt_position` = `int32_t` frame index at one profile fps (`double` only with `DOUBLE_MLT_POSITION`) [V] | Mostly CPU. GPU via Movit (OpenGL, GPL) and a newer `MOD_PLACEBO` module [V: options in CMake] | MLT XML | Upstream now has an **MSVC CI** (`build-windows-msvc.yml`, vcpkg manifest) and an MSYS2/MinGW CI [V]. **No `mlt` port in the microsoft/vcpkg registry** [V: `ports/mlt` returns 404] |
| **Kdenlive** | GPL-3 | App on top of MLT | Its own `TimelineModel`/`TrackModel`/`ClipModel`, which wrap `Mlt::Tractor`; undo/redo built from composable lambdas [V] | MLT int frames | MLT (CPU) | `.kdenlive` = MLT XML [I] | Built with KDE Craft; the docs say "On Windows choose MinGW as compiler!" [V] |
| **Shotcut** | GPL-3 [V] | App on top of MLT + Qt 6 + FFmpeg [V] | Its MLT playlist and tractor are exposed almost directly | MLT int frames | MLT (CPU) | `.mlt` (MLT XML) | Has a `scripts/build-shotcut-msys2.sh` script, so MSYS2/MinGW [V] |
| **Olive 0.2** (rewrite) | GPL-3 [V] | Node-graph engine, Qt (Qt 5 default, Qt 6 experimental) [V] | Sequences are node graphs; tracks are nodes | `olive::core::rational` wraps FFmpeg `AVRational` (int num/den) [V] | OpenGL renderer, OCIO 2.1+, OIIO, OpenEXR [V] | `.ove` XML [I] | CI uses **MSVC** (`ilammy/msvc-dev-cmd`, windows-2019) [V]. Development has stalled: last push 2024-12-05, still "alpha" [V] |
| **libopenshot** | LGPL-3-or-later (commercial license also offered) [V] | C++ library: FFmpeg readers/writers plus Qt `QImage` compositing | `Timeline` of `Clip`s with layer numbers and keyframe curves | **`float` seconds** (`ClipBase::position/start/end`) [V] | CPU (QImage); `CacheMemory`/`CacheDisk` frame caches [V: file names] | JSON (`.osp`) [I] | **MSYS2/MinGW only**: "only been tested with the GNU compiler (including MSYS2/MinGW for Windows)" [V] |
| **Blender VSE** | GPL-2.0-or-later [V] | Sequencer inside Blender | Strips on channels | int frames with `frs_sec` (short) and `frs_sec_base` (float); `FRA2TIME` converts using doubles [V] | CPU image processing, GPU drawing [I] | `.blend` | **MSVC only**: `if(NOT MSVC) message(FATAL_ERROR "Compiler is unsupported")` [V] |
| **GStreamer Editing Services** | LGPL [V] | High-level API on GStreamer and NLE (successor to GNonLin) [V] | `GESTimeline` → `GESLayer`s (user-visible) and `GESTrack`s (output streams) [V] | `GstClockTime` in nanoseconds (guint64) [V/I] | GStreamer pipelines; GL elements optional [I] | `.xges` [I] | Official Windows SDK is **MSVC** x86_64 (`gstreamer-1.0-msvc-x86_64`) [V] |
| **OpenTimelineIO** | Apache-2.0 [V] | Interchange model plus adapters, not a render engine | Timeline → Stack → Track → Clip/Gap/Transition | `RationalTime{double value, double rate}` [V] | n/a | `.otio` JSON (adapters for FCPXML, AAF, EDL, etc.) | CMake C++ core builds with MSVC [I] |
| **FFmpeg libs** 9.x | LGPL-2.1+ by default; GPL/nonfree are opt-in [V] | Demux/decode/encode/filter/scale/resample | n/a (`libavfilter` graphs) | `AVRational` time_base with int64 pts | HW decode/encode: VideoToolbox, D3D11VA/D3D12VA, NVDEC/NVENC, QSV, AMF, Vulkan [V: configure] | n/a | MSVC through vcpkg (`ffmpeg` port 9.1) [V]. FFmpeg's `configure` still needs a POSIX shell, which vcpkg supplies [I] |
| **whisper.cpp** | MIT [V] | ggml-based Whisper inference | n/a | n/a | Apple Silicon: "inference runs fully on the GPU via Metal"; Core ML/ANE encoder; Vulkan/CUDA/OpenVINO [V] | ggml model files | **MSVC and MinGW** both supported [V] |

### A.2 Notes per project

- **MLT** [V: https://www.mltframework.org/docs/framework/, https://github.com/mltframework/mlt]
  - Frames are pulled lazily: "the image and audio need not be extracted from the source until the get image and audio methods are invoked."
  - "threading is typically in the domain of the consumer implementation": the consumer runs real-time and frame-threaded rendering. `mlt_pool` handles buffer pooling. The `producer_avformat` cache sits in the avformat module.
  - The repo ships a `vcpkg.json` manifest. Its dependencies include `ffmpeg`, `fftw3`, `rubberband`, `opencv[contrib]`, `qtbase`, `qtsvg`, `frei0r`, `sdl2`, and `glib`. Note that `fftw3` and `rubberband` are GPL.
  - https://github.com/mltframework/mlt/blob/master/vcpkg.json
  - https://github.com/mltframework/mlt/blob/master/.github/workflows/build-windows-msvc.yml
  - The old Windows build page says MinGW and is marked "out-of-date": https://www.mltframework.org/docs/windowsbuild/
- **Kdenlive** [V: https://invent.kde.org/multimedia/kdenlive/-/raw/master/dev-docs/build.md, https://github.com/KDE/kdenlive/blob/master/src/timeline2/model/timelinemodel.hpp]
  - Requires Qt ≥ 6.10, KF6 ≥ 6.21, and MLT ≥ 7.42.
  - The design is worth studying. Kdenlive keeps its **own authoritative timeline model** and treats MLT as the render backend. That is the pattern we would need even if we adopted MLT.
- **Shotcut**: https://github.com/mltframework/shotcut (README, `scripts/`).
- **Olive**: https://github.com/olive-editor/olive, https://github.com/olive-editor/core/blob/master/include/olive/core/util/rational.h
  - Its rational type and OCIO-first color pipeline are good design references.
  - The code is GPL-3, so **do not copy code** from it into a closed-source product.
- **libopenshot**: https://github.com/OpenShot/libopenshot, https://github.com/OpenShot/libopenshot/blob/develop/src/ClipBase.h, https://github.com/OpenShot/libopenshot/wiki/Windows-Build-Instructions
  - Its float-seconds timing is the anti-pattern for frame-accurate work.
- **Blender**: https://github.com/blender/blender/blob/main/build_files/cmake/platform/platform_win32.cmake, `DNA_scene_types.h`
- **GES**: https://gstreamer.freedesktop.org/documentation/gst-editing-services/index.html and https://gstreamer.freedesktop.org/documentation/installing/on-windows.html
- **OTIO**: https://github.com/AcademySoftwareFoundation/OpenTimelineIO/blob/main/src/opentime/rationalTime.h
  - Its time values are doubles, so OTIO is better suited to interchange than to an internal edit model.
- **whisper.cpp**: https://github.com/ggml-org/whisper.cpp (README)

### A.3 Which projects build with MSVC

- **MSVC is supported**: FFmpeg (via vcpkg), MLT (upstream CI only, not in the vcpkg registry), Olive, Blender (MSVC is required), GStreamer/GES (official MSVC SDK), OTIO, and whisper.cpp.
- **MinGW/MSYS2 is the documented or shipped path**: Kdenlive (Craft + MinGW), Shotcut (MSYS2 script), and libopenshot ("only tested with GNU").

---

## B. Licensing for closed-source commercial distribution

### B.1 Qt 6 (LGPLv3)

**Obligations under LGPLv3** [V: https://www.qt.io/licensing/open-source-lgpl-obligations]
- With dynamic linking, "it is possible ... to keep application source code proprietary".
- Users must be able to "change and re-link the library ... including reverse engineering".
- You must provide the complete corresponding source of Qt, including your modifications.
- You must include the LGPL license text.
- You must provide installation information, which rules out tivoization.
- You may not impose any restriction on these freedoms.
- **Practical rules:**
  - Ship Qt as shared libraries: DLLs on Windows, `.framework`s in `Contents/Frameworks` on macOS.
  - Do not statically link Qt.
  - Do not modify Qt without publishing the changes.
  - Allow reverse engineering of Qt in the EULA.
  - Include the license texts and an offer for Qt source.

**Qt 6 modules that are GPLv3-only (or commercial)** [V: https://doc.qt.io/qt-6/licensing.html (Qt 6.12 page) and the module index pages]
- **Avoid in a closed-source build:**
  - Qt Charts
  - Qt Data Visualization
  - Qt Graphs
  - Qt Quick 3D and Quick 3D Physics
  - **Qt Quick Timeline**
  - Qt Lottie Animation
  - Qt Virtual Keyboard
  - Qt Canvas Painter
  - Qt Qml Compiler (qmlsc)
  - Qt HTTP Server
  - Qt GRPC
  - Qt CoAP
  - Qt MQTT
  - Qt Network Authorization
  - Qt Wayland Compositor
- Qt **Shader Tools**:
  - The runtime library is LGPLv3/GPLv2 (since Qt 6.3).
  - The **`qsb` tool is GPLv3**. That is fine as a build-time tool, as long as its output is not GPL-encumbered [I].
- Qt tools and utilities are "GPL version 3, with Qt GPL exception 1.0" [V]. Using them to build your app is fine [I].
- **Safe (LGPLv3) modules for us:** Core, Gui, Widgets, OpenGL/OpenGLWidgets, Concurrent, Network, Qml/Quick (without qmlsc), Svg, Multimedia, and ShaderTools runtime [V/I: Multimedia and ShaderTools pages checked].

**Qt Multimedia's FFmpeg backend** [V: https://doc.qt.io/qt-6/qtmultimedia-index.html]
- Qt Multimedia is LGPLv3/GPLv2.
- It uses **FFmpeg 9.0.2** through **dynamic linking**: "applications must either bundle FFmpeg binaries in their installer or depend on FFmpeg being installed".
- The FFmpeg libraries that Qt's installer provides include "only ... features that agree with the permissive licenses", meaning LGPL builds.
- Backends:
  - `darwin` on macOS.
  - The Windows WMF backend is deprecated since Qt 6.10.
- If we use our own FFmpeg for the engine and Qt Multimedia only for audio I/O or nothing at all, we avoid shipping two FFmpeg copies [I].

**aqtinstall / install-qt-action binaries**
- aqtinstall is MIT. It downloads the **official prebuilt binaries from the Qt download mirrors**, and "aqtinstall installs Qt SDK as of a (L)GPL Free Software" [V: https://github.com/miurahr/aqtinstall].
- These are the same open-source binaries that the Qt online installer delivers. Using them under LGPLv3 is acceptable as long as you meet the obligations above [I].
- aqtinstall is not affiliated with The Qt Company [V].
- Qt sources for the LGPL source offer can be fetched with `aqt install-src` [I].

### B.2 FFmpeg (LGPL vs GPL)

**FFmpeg's LGPL checklist** [V: https://ffmpeg.org/legal.html]
- Compile without `--enable-gpl` and without `--enable-nonfree`.
- **Use dynamic linking.**
- Distribute the matching source, a changes.diff, and the configure line.
- Host the source alongside the binaries.
- Credit FFmpeg ("code of FFmpeg licensed under the LGPLv2.1") in the about box, on download pages, and in the EULA.
- Do not prohibit reverse engineering.
- Do not obfuscate DLL names.
- Avoid GPL libraries such as libx264.
- On patents, FFmpeg says "We do not know"; commercial use carries risk.

**GPL- and nonfree-triggering components** [V: FFmpeg `configure` on master]
- `EXTERNAL_LIBRARY_GPL_LIST`: avisynth, frei0r, libcdio, libdavs2, libdvdnav, libdvdread, librubberband, libvidstab, **libx264**, **libx265**, libxavs, libxavs2, libxvid.
- `EXTERNAL_LIBRARY_NONFREE_LIST`: decklink, **libfdk_aac**, libfdk_xhe_aac, libmpeghdec. `HWACCEL_LIBRARY_NONFREE_LIST`: cuda_nvcc, cuda_sdk. Building with any of these makes the binary unredistributable.
- `VERSION3` (moves to LGPLv3): gmp, libaribb24, libastcenc, liblensfun, opencore-amr, vo-amrwbenc, mbedtls, rkmpp.
- Several **native filters require `gpl`**: blackframe, boxblur, colormatrix, cropdetect, delogo, eq, hqdn3d, interlace, kerndeint, mpdecimate, nnedi, perspective, pp7, pullup, smartblur, spp, signature, and others. In an LGPL build these filters are not available, so we need to write our own equivalents.

**vcpkg `ffmpeg` port** [V: https://github.com/microsoft/vcpkg/blob/master/ports/ffmpeg/vcpkg.json, version 9.1 port-version 3]
- `default-features`: `avcodec, avdevice, avfilter, avformat, swresample, swscale`. The default build is **LGPL-2.1+**.
- **Features that switch the build to GPL:**
  - `gpl`
  - `x264`, `x265`, `rubberband`, `avisynthplus`, `dvdvideo` (each depends on `ffmpeg[gpl]`)
  - `all-gpl`
- **Features that make the build nonfree:** `nonfree`, `fdk-aac` ("GPL-incompatible patent-encumbered HE-AAC"), and `all-nonfree`.
- **Features that move it to LGPLv3:** `version3`, and `openssl` (which pulls in `version3`).
- `all` = "all ... compatible with the lgpl license". It includes openh264, nvcodec, amf, qsv, vulkan, svt-av1, dav1d, aom, vpx, opus, and others.
- The portfile writes the matching COPYING file into the package based on configure's "License:" line. We can **assert in CI** that it reads "LGPL version 2.1 or later".
- **Triplet trap** [V: vcpkg `triplets/`]:
  - `x64-windows` is dynamic.
  - **`arm64-osx` is static.**
  - On macOS, use **`arm64-osx-dynamic`** (a community triplet) or an overlay triplet so FFmpeg is linked dynamically, as the LGPL checklist requires.

**Hardware and OS encoders under an LGPL build** [V: configure lists]
- These appear in `HWACCEL_AUTODETECT_LIBRARY_LIST` and in **neither** the GPL list nor the nonfree list, so they are LGPL-compatible:
  - `videotoolbox` (h264/hevc/prores_videotoolbox)
  - `mediafoundation` (`h264_mf_encoder_deps="mediafoundation"`)
  - `nvenc` / `ffnvcodec`
  - `amf`, `d3d11va`, `vulkan`
- **nv-codec-headers** carry NVIDIA's MIT-style notice: "Permission is hereby granted, free of charge..." [V: https://github.com/FFmpeg/nv-codec-headers, `nvEncodeAPI.h`]. They match Video Codec SDK 13.1 and require driver ≥ 610 [V]. NVENC is dlopen'd from the driver at runtime [I].
  - Only `cuda_nvcc`, `cuda_sdk`, and libnpp (used for filters like `scale_npp`) are nonfree. Leave them off.
- **Native ProRes encoders** (`prores`, `prores_aw`, `prores_ks`) are LGPL code inside libavcodec [V: configure].

**OpenH264** [V: https://github.com/cisco/openh264 (BSD-2-Clause), https://www.openh264.org/BINARY_LICENSE.txt, https://www.openh264.org/faq.html]
- The source is BSD-2-Clause.
- Cisco covers the H.264 patent royalties **only for Cisco's prebuilt binary**, and only if that binary is "separately downloaded to an end user's device, and not integrated into or combined with third party software prior to being downloaded."
- The user must be able to enable or disable it.
- You must show the attribution "OpenH264 Video Codec provided by Cisco Systems, Inc."
- **If you compile it yourself, you pay the royalties yourself.**
- It is mainly a Constrained Baseline encoder, which is weak for a pro NLE [V: FAQ].

### B.3 MLT

- The core is **LGPL-2.1** [V: README "MLT is a LGPL multimedia framework"; GitHub SPDX LGPL-2.1].
- The repo also contains `GPL` and `GPLv3` files [V].
- **Modules marked GPL in CMake** [V: https://github.com/mltframework/mlt/blob/master/CMakeLists.txt]:
  - `MOD_NORMALIZE`, `MOD_OPENFX`, **`MOD_PLUSGPL`**, **`MOD_QT6`**, `MOD_RESAMPLE`, **`MOD_RUBBERBAND`**, `MOD_VIDSTAB`, `MOD_XINE`.
  - LADSPA, LV2, and VST2 support is also GPL.
  - The options `GPL` and `GPL3` both default **ON**.
  - With `-DGPL=OFF`, CMake forces all of these modules off.
- **Hidden GPL dependencies:**
  - The LGPL `plus` and `qt` modules link **FFTW3 (GPL)** when it is found (`USE_FFTW`).
  - Movit (GPU effects) is GPL [I].
- **Consequence:** an LGPL-only MLT has no Qt producers (`qtext`/`kdenlivetitle`), no time stretch (rubberband), and no stabilization. Those are exactly the features an NLE needs, so we would need to rewrite them.

### B.4 Codec patents (summary, not legal advice)

**H.264/AVC**
- The pool is administered by **Via Licensing Alliance**, which absorbed MPEG LA in 2023 [V/I: https://www.via-la.com/licensing-2/avc-h-264/avc-h-264-license-fees].
- Reported terms for end-product encoders and decoders [I: secondary sources]:

  | Units per year | Royalty per unit |
  |---|---|
  | First 100,000 | Free |
  | 100,001 – 5,000,000 | $0.20 |
  | Above 5,000,000 | $0.10 |

  There is also an annual cap. Check the current terms directly with Via LA.

**HEVC**
- HEVC is fragmented across **Access Advance**, a Via LA HEVC pool, and independent licensors [I].

**AAC**
- AAC is licensed through Via LA [I].

**Lowest-risk approach** [I]
- Use OS-provided encoders: VideoToolbox (H.264, HEVC, ProRes) and AudioToolbox `aac_at` on macOS; Media Foundation (`h264_mf`) on Windows.
- In those cases the OS vendor has licensed the codec implementation. Whether that fully covers the app distributor is a question for counsel.
- HEVC on Windows typically needs the user to install HEVC Video Extensions.
- **Shipping software encoders adds royalty exposure.** This applies to FFmpeg's native AAC encoder and to OpenH264 built from source.

**ProRes**
- Apple runs a licensing and certification program (contact ProRes@apple.com) and publishes a list of authorized products [V: https://support.apple.com/118584].
- Apple warns that unauthorized implementations "like FFmpeg" may cause errors and incompatibility [V/I: same page, via search summary].
- FFmpeg's ProRes encoders are reverse-engineered and unofficial.
- **On macOS, encode ProRes with `prores_videotoolbox` or AVFoundation**, which is Apple's own encoder.
- On Windows, ProRes **export** through `prores_ks` is legally grey. Either gate it behind a license review or offer decode only [I].

### B.5 AI and audio components (all permissive)

| Component | License | Source |
|---|---|---|
| whisper.cpp | MIT | [V] https://github.com/ggml-org/whisper.cpp |
| OpenAI Whisper model weights | MIT: "Whisper's code and model weights are released under the MIT License." | [V] https://github.com/openai/whisper |
| ONNX Runtime | MIT | [V] https://github.com/microsoft/onnxruntime |
| Silero VAD | MIT ("Copyright (c) 2020-present Silero Team") | [V] https://github.com/snakers4/silero-vad |
| OpenTimelineIO | Apache-2.0 | [V] |

For all of these, include the license texts in the About/Notices screen.

---

## C. GitHub Actions runners

### C.1 macOS runner labels

Sources: [V] https://docs.github.com/en/actions/reference/runners/github-hosted-runners and https://github.com/actions/runner-images

| Label | Image / architecture | Hardware |
|---|---|---|
| `macos-latest` | **macOS 26 arm64** | 3 vCPU (M1), 7 GB RAM |
| `macos-26` | macOS 26 arm64 | 3 vCPU (M1), 7 GB RAM |
| `macos-15` | macOS 15 arm64 | 3 vCPU (M1), 7 GB RAM |
| `xcode-27` | Xcode 27 arm64 | 3 vCPU (M1), 7 GB RAM |
| `macos-15-intel`, `macos-26-intel` | Intel x64 | 4 CPU, 14 GB RAM |
| `-xlarge` / `-large` | Larger arm64 / Intel runners | Paid |

- **`macos-14` is no longer listed** among the available images. Treat it as retired and use `macos-15` or `macos-26`.
- The macOS 15 arm64 image has Xcode 16.4 (default) through 26.3, CMake 3.31.5, 4.1.2, and 4.5.1, Ninja 1.13.2, and Homebrew [V: macos-15-arm64-Readme.md].

### C.2 Windows runner labels

- `windows-latest` and `windows-2025` map to Windows Server 2025.
- `windows-2025-vs2026` is a variant with VS 2026.
- `windows-2022` is still GA.
- `windows-11-arm` is also available.
- Public repos get 4 CPU and 16 GB RAM; private repos get 2 CPU and 8 GB RAM.
- The windows-2025 image includes [V: Windows2025-Readme.md]:
  - **Visual Studio Enterprise 2022 17.14**
  - **CMake 3.31.6** and **Ninja 1.13.2**
  - **vcpkg** at `C:\vcpkg` (`VCPKG_INSTALLATION_ROOT`)
  - MSYS2 at `C:\msys64` (not on PATH)
  - Windows SDK 10.0.26100

### C.3 Billing

Source: [V] https://docs.github.com/en/billing/concepts/product-billing/github-actions

**Included compute:** "The use of standard GitHub-hosted runners is free: In public repositories". Private repos draw down a monthly dollar allowance:

| Plan | Included compute per month |
|---|---|
| Free / Free for organizations | **$12** |
| Pro / Team | **$18** |
| Enterprise Cloud | $300 |

**Per-minute prices:**

| Runner | Price per minute |
|---|---|
| Linux 2-core | **$0.006** |
| Windows 2-core | **$0.010** |
| macOS 3- or 4-core (M1 or Intel) | **$0.062** |

**Effective multiplier [derived]:**
- The docs no longer publish a "minute multiplier". The prices imply that **macOS costs about 10.3× Linux and about 6.2× Windows**.
- On a Free-plan private repo, $12 covers about **190 macOS minutes per month**, or about 290 on Pro/Team. On the same plans, $12 covers 2,000 Linux minutes and 1,200 Windows minutes.
- **Implication:** keep the repo public, or run macOS jobs only on `main`, on tags, or on manual triggers. Use path filters and caching aggressively.

### C.4 GPU and Metal on hosted macOS

- The official docs say only: "Nested-virtualization is not supported due to the limitation of Apple's Virtualization Framework" [V].
- Earlier doc revisions also said Metal Performance Shaders (MPS) were unsupported. Community reports confirm that MPS/PyTorch fails [I: https://github.com/actions/runner-images/issues/9254, search results].
- The VMs expose an Apple paravirtualized GPU, so basic Metal and RHI rendering *may* work while MPS does not [I].
- **Recommendation for CI tests:**
  - Run logic and model tests headless (`QT_QPA_PLATFORM=offscreen`, or the `minimal` platform plugin).
  - Treat GPU and Metal render tests as best-effort.
  - Add a probe step (`system_profiler SPDisplaysDataType`, plus a tiny `MTLCreateSystemDefaultDevice` check) before relying on them.
  - Pixel-exact render tests should use a CPU reference path, or run on a self-hosted Apple Silicon Mac.
- **GPU runners:** GitHub's "GPU-powered runners" are Linux and Windows larger runners only. There is no macOS GPU runner [V/I].

### C.5 Qt installation

- **`jurplel/install-qt-action@v4`** [V: README]. Key inputs:
  - `version` (default 6.8.3; ranges allowed)
  - `host` (`windows`/`mac`/`linux`/`*_arm64`)
  - `target` (`desktop`)
  - `arch` (e.g. `win64_msvc2022_64`; macOS is `clang_64`, a universal x86_64+arm64 binary)
  - `modules`
  - `cache: true`
  - `aqtversion` (default `==3.3.*`)

### C.6 vcpkg binary caching

- **The `x-gha` (GitHub Actions cache) provider has been removed** [V: https://learn.microsoft.com/en-us/vcpkg/consume/binary-caching-github-actions-cache, which points to vcpkg-tool PR #1662].
- **Current options:**
  - **(a) GitHub Packages NuGet feed.** Set `VCPKG_BINARY_SOURCES="clear;nuget,https://nuget.pkg.github.com/<owner>/index.json,readwrite"`. This is exactly what MLT's MSVC CI does, with `lukka/run-vcpkg@v11` [V].
  - **(b) The `files` provider combined with `actions/cache`** on a local directory [I].
- Use `lukka/run-vcpkg` and `lukka/run-cmake`, or call vcpkg manually with a pinned `builtin-baseline`.

---

## D. Recommendation: custom engine on Qt 6 + FFmpeg vs Qt 6 + MLT

### D.1 Requirements that drive the decision

- Rational time, so mixed frame rates (23.976, 29.97, 25, 59.94) and sample-accurate audio are exact.
- FCP-style magnetic primary storyline, connected clips, compound clips, roles, and ripple/roll/slip/slide with lane-free collision avoidance.
- GPU (Metal) rendering on Apple Silicon.
- Closed-source distribution.

### D.2 Comparison

| Criterion | (1) Qt 6 + FFmpeg + custom engine | (2) Qt 6 + MLT |
|---|---|---|
| Time model | Our choice. Use `int64 value / int32 timescale`, the CMTime/AVRational style; avoid doubles. | `int32` frame index at **one profile fps** [V]. Cannot represent sub-frame or mixed-rate edits natively, and an int32 index overflows at about 414 days at 60 fps (minor). |
| Magnetic timeline | Native data model. The storyline is a spine with anchored connected clips. | MLT's playlist/tractor is track-and-lane based. We would still need our own authoritative model and a translation layer to tractors, which is what Kdenlive does [V]. That doubles the state and the sync bugs. |
| Rendering | Our own Qt RHI (Metal/D3D) compositor with GPU upload of decoded frames (VideoToolbox → `CVPixelBuffer` → Metal texture, zero-copy). | MLT is CPU `mlt_frame` image-centric. The GPU path (Movit, OpenGL) is GPL and deprecated in practice, and OpenGL is deprecated on macOS [I]. |
| License | FFmpeg LGPL (dynamic) + Qt LGPL. Clean. | MLT core is LGPL, but the most useful modules (qt6, plusgpl, rubberband, vidstab, resample, normalize, openfx, FFTW use) are GPL. **We would have to build with `-DGPL=OFF` and lose them** [V]. |
| Windows MSVC / vcpkg | FFmpeg is a first-class vcpkg port [V]. | Not in the vcpkg registry [V]. We would maintain an overlay port based on upstream's manifest and MSVC CI. |
| Time to first playback | Slower: we write the decode cache, A/V sync, and playback clock. | Faster: there are ready-made consumers, playlists, and transitions. |
| Long-term control | Full: frame cache policy, proxy/optimized media, background render, threading. | Bound by MLT's consumer-driven threading and its XML/property model. |

### D.3 Recommendation

**Choose option (1): Qt 6 (LGPL modules only) + FFmpeg libs (LGPL, dynamic) + a custom engine.**

**Reasons:**
- **Rational time and FCP semantics are the core of the product.** MLT's int32 single-rate frame model and its track/tractor model are a semantic mismatch. Kdenlive shows that even mature MLT apps end up keeping their own timeline model on top, so MLT would only save us the render plumbing.
- **The pieces of MLT we would want are GPL.** A closed-source build forces `GPL=OFF` and removes the Qt producers, time-stretch, and stabilization. The license advantage of MLT mostly evaporates.
- **The Apple Silicon GPU path is easier to build ourselves.** MLT's GPU story is OpenGL/Movit (GPL). A custom engine can do zero-copy VideoToolbox → Metal through Qt RHI.
- **The MSVC/vcpkg workflow is simpler.** The FFmpeg port is maintained; MLT would need an overlay port.

**Mitigations for option (1)'s cost:**
- Borrow designs, not code:
  - Kdenlive's lambda-composed undo/redo and its timeline-model/backend split.
  - Olive's rational type and node graph.
  - MLT's lazy frame pull and consumer read-ahead.
  - OTIO's range semantics.
- Use the **OTIO C++ library (Apache-2.0)** for interchange (FCPXML, EDL, AAF adapters), but keep an int64 rational type internally.
- Rewrite the GPL-only FFmpeg filters we need (eq, boxblur, hqdn3d, delogo, etc.) as GPU shaders.

**License guardrails to bake into CI:**
- Assert that FFmpeg reports "License: LGPL version 2.1 or later".
- Use dynamic triplets: `x64-windows` and `arm64-osx-dynamic`.
- Keep a deny-list of GPL Qt modules, and of vcpkg features `gpl`, `nonfree`, `x264`, `x265`, `fdk-aac`, and `rubberband`.
- Generate a NOTICE/About page plus a source-offer bundle for Qt and FFmpeg.

**Encoders:**
- **macOS:** VideoToolbox for H.264, HEVC, and ProRes, plus AudioToolbox AAC.
- **Windows:** Media Foundation, NVENC, AMF, and QSV.
- **Software fallbacks:** avoid OpenH264 built from source, x264, and fdk-aac.
- Get counsel to review patent exposure before shipping software H.264/HEVC/AAC encoders.
