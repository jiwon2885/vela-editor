# LICENSES.md — Third-party components and license obligations

Goal: keep **closed-source commercial distribution possible**. The user approved LGPL-only
on 2026-12-07. Not legal advice; a lawyer should review before a commercial release.

| Component | Version | License | How used | Obligations / notes |
|---|---|---|---|---|
| Qt (Core, Gui, Widgets, Multimedia) | 6.10.3 | LGPLv3 (open-source binaries via aqtinstall / install-qt-action) | Dynamic linking | Ship LGPL text, offer Qt source, allow relinking (dynamic libs satisfy this), allow reverse engineering for debugging Qt modifications in the EULA. **Never** use GPL-only modules: Charts, Data Visualization, Graphs, Quick 3D, Quick Timeline, Lottie, Virtual Keyboard, Qt Quick Compiler (qmlsc), HTTP Server, gRPC/Protobuf, MQTT, CoAP. |
| Qt Multimedia FFmpeg backend | bundled by Qt | LGPL | Only `QAudioSink` is used | No GPL codecs in Qt's backend build |
| FFmpeg (libavcodec/format/filter/util, swscale, swresample) | 9.1 (vcpkg) | **LGPL-2.1-or-later** | Dynamic linking (DLL/dylib) | Build has no `gpl`, `version3`, `nonfree`, x264, x265, fdk-aac. Ship the license text and source offer/link with the exact build config. GPL-only filters (eq, boxblur, hqdn3d, delogo, …) are unavailable, so we write our own. |
| nv-codec-headers (ffnvcodec) | vcpkg | MIT | NVENC/NVDEC on Windows | Runtime needs an NVIDIA driver. Falls back if absent. |
| nlohmann-json | vcpkg | MIT | Header-only | Include the notice. |
| pugixml | 1.16 (vcpkg) | MIT | Static library (FCPXML import/export) | Include the notice. |
| Final Cut Pro identifiers in FCPXML | — | Interchange data | The "Basic Title" template uid string written into exported FCPXML so FCP can map titles | Factual identifier for interoperability; no Apple code or assets are copied. |
| Catch2 | v3 (vcpkg) | BSL-1.0 | Tests only (not shipped) | None for binaries |
| Apple frameworks (VideoToolbox, CoreMedia, CoreVideo, AudioToolbox) | macOS SDK | Apple SDK terms | System frameworks | — |
| Microsoft Media Foundation | Windows | OS component | `h264_mf` / `hevc_mf` encoders | — |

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

## Planned (Phase 3)
| Component | License | Notes |
|---|---|---|
| whisper.cpp | MIT | Local speech recognition |
| Whisper model weights (OpenAI) | MIT | Downloaded on demand, never bundled by default |
| ONNX Runtime | MIT | Optional inference backend |
| Silero VAD | MIT | Voice activity detection |
| OpenTimelineIO | Apache-2.0 | Optional interchange |

Any new dependency must be added here **before** merging, with version, license and how it's linked.
