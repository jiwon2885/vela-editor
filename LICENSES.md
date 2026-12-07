# LICENSES.md — Third-party components and license obligations

Goal: keep **closed-source commercial distribution possible**. The user approved LGPL-only
on 2026-12-07. Not legal advice; a lawyer should review before a commercial release.

| Component | Version | License | How used | Obligations / notes |
|---|---|---|---|---|
| Qt (Core, Gui, Widgets, Multimedia, Network) | 6.10.3 | LGPLv3 (open-source binaries via aqtinstall / install-qt-action) | Dynamic linking | Ship LGPL text, offer Qt source, allow relinking (dynamic libs satisfy this), allow reverse engineering for debugging Qt modifications in the EULA. **Never** use GPL-only modules: Charts, Data Visualization, Graphs, Quick 3D, Quick Timeline, Lottie, Virtual Keyboard, Qt Quick Compiler (qmlsc), HTTP Server, gRPC/Protobuf, MQTT, CoAP. |
| Qt Multimedia FFmpeg backend | bundled by Qt | LGPL | Only `QAudioSink` is used | No GPL codecs in Qt's backend build |
| FFmpeg (libavcodec/format/filter/util, swscale, swresample) | 9.1 (vcpkg) | **LGPL-2.1-or-later** | Dynamic linking (DLL/dylib) | Build has no `gpl`, `version3`, `nonfree`, x264, x265, fdk-aac. Ship the license text and source offer/link with the exact build config. GPL-only filters (eq, boxblur, hqdn3d, delogo, …) are unavailable, so we write our own. |
| nv-codec-headers (ffnvcodec) | vcpkg | MIT | NVENC/NVDEC on Windows | Runtime needs an NVIDIA driver. Falls back if absent. |
| nlohmann-json | vcpkg | MIT | Header-only | Include the notice. |
| pugixml | 1.16 (vcpkg) | MIT | Static library (FCPXML import/export) | Include the notice. |
| Final Cut Pro identifiers in FCPXML | — | Interchange data | The "Basic Title" template uid string written into exported FCPXML so FCP can map titles | Factual identifier for interoperability; no Apple code or assets are copied. |
| Qt Network | 6.10.3 | LGPLv3 | Dynamic linking (`vela_ui`), only for user-initiated speech model downloads (`ModelManager`) | Same as Qt above. TLS through the OS backend plugins (Schannel on Windows, Secure Transport on macOS) deployed by windeployqt/macdeployqt. |
| whisper.cpp | 1.8.6 (vcpkg) | MIT | Dynamic library (`whisper.dll` / `libwhisper.dylib`), used by `vela_ai` for on-device speech recognition | Include the notice. Built without examples/server; no network code is used. |
| ggml | vcpkg port 1.0.0 (whisper.cpp's tensor library) | MIT | Dynamic libraries (`ggml`, `ggml-base`, `ggml-cpu`; `ggml-metal` on macOS via the `metal` feature) | Include the notice. The vcpkg port builds the CPU backend without AVX/AVX2/FMA/F16C (portable baseline); speech recognition is therefore slower on x64 than an AVX build. |
| libebur128 | 1.2.6 (vcpkg) | MIT | Dynamic library, used by `vela_ai` for EBU R128 / ITU-R BS.1770 loudness | Include the notice. |
| Whisper model weights (OpenAI, ggml conversion by whisper.cpp) | tiny / base / small (multilingual) | MIT | **Not bundled.** Downloaded only when the user clicks Download in the AI panel, from huggingface.co/ggerganov/whisper.cpp, verified by size and published SHA-256, stored in the user's app data folder | Mention the MIT license of the weights in the about/notices if models are ever bundled. |
| Catch2 | v3 (vcpkg) | BSL-1.0 | Tests only (not shipped) | None for binaries |
| Apple frameworks (VideoToolbox, CoreMedia, CoreVideo, AudioToolbox) | macOS SDK | Apple SDK terms | System frameworks | — |
| Microsoft Media Foundation | Windows | OS component | `h264_mf` / `hevc_mf` encoders | — |

No new third-party components were added for color curves, stabilization, title animation or the plug-in
ABI. Notes:
- **Stabilization** is Vela's own code (phase correlation, path smoothing, warp). FFmpeg's `vidstab` filter
  (libvidstab, GPL) is not used and not built; the `deshake` filter is not used either.
- **Plug-ins** are separate libraries loaded at run time; their licenses are their authors'. Vela ships none
  (the `examples/plugins/invert` example is Vela's own code and is not packaged). A plug-in bundled with a
  release would need its license reviewed like any other component.

## Codec and patent notes (summary)
- **H.264/AVC and AAC:** patent pools (Via LA). Encoding through the OS's own encoder
  (VideoToolbox, Media Foundation) is generally covered by the OS vendor's license; NVENC depends on the
  NVIDIA driver terms. Shipping our own H.264 software encoder would need our own licensing review.
  This is why the LGPL build has no x264.
- **HEVC:** several pools (Access Advance, Via LA, others). Use OS/hardware encoders only.
- **ProRes:** FFmpeg's `prores_ks` is an unofficial, reverse-engineered implementation. On macOS we prefer
  `prores_videotoolbox` (Apple's). Shipping ProRes encoding on Windows needs a legal review before release.
- **OpenH264 (Cisco):** BSD source, but Cisco only pays the patent royalties when users download Cisco's
  own binary at runtime. It cannot be bundled. It is not used at present.

## Planned (Phase 3, not yet used)
| Component | License | Notes |
|---|---|---|
| ONNX Runtime | MIT | Optional inference backend (deliberately not added yet: too heavy for the current features) |
| Silero VAD | MIT | Voice activity detection |
| OpenTimelineIO | Apache-2.0 | Optional interchange |

Any new dependency must be added here **before** merging, with version, license and how it's linked.
