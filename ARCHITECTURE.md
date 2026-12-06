# ARCHITECTURE.md

## 1. Technology decisions

| Area | Choice | Why | Alternatives rejected |
|---|---|---|---|
| Language | C++20 | Native performance, mature media ecosystem, same code on Windows/macOS | Rust (immature video-editing UI stack); Electron/Tauri (heavy or web-UI based) |
| UI | Qt 6.10 Widgets (LGPLv3, dynamically linked) | Native desktop look, HiDPI, trackpad gestures, good custom painting for timeline; runs on both OSes | QML (possible later for panels; Widgets give finer control for a dense pro UI). AppKit/SwiftUI (macOS-only) |
| Media I/O | FFmpeg 9.1 libraries via vcpkg, **LGPL build** | Industry-standard demux/decode/encode; hardware encoders on both OSes | MLT (see §5); GStreamer (heavier, harder to get frame-exact seeking) |
| Build | CMake 3.25+ presets, Ninja, vcpkg manifest pinned to a baseline | Reproducible builds; same commands locally and in CI | Conan (no advantage here) |
| Serialization | nlohmann-json (MIT) | Simple, versioned project format | XML |
| Tests | Catch2 v3 (BSL-1.0) + CTest | Lightweight; good CMake discovery | GoogleTest |
| AI (Phase 3) | whisper.cpp (MIT), ONNX Runtime (MIT), loaded lazily | On-device, permissive licenses | Cloud APIs (privacy; only with user opt-in) |

Technology validation (Phase 0) is recorded in TASKS.md T0-x with evidence. The engine runs on
FFmpeg directly. MLT was evaluated on paper but not prototyped; see RESEARCH.md for the reasons.

## 2. Module map

```
┌───────────────────────────── src/app (Qt Widgets) ─────────────────────────────┐
│ MainWindow  MediaBrowser  ViewerWidget  TimelineWidget  Inspector  ExportDialog │
│ Document (project, selection, undo/redo, gestures)   PlaybackEngine (threads)  │
└───────────────────────────────┬─────────────────────────────────────────────────┘
                                │ immutable Snapshot (shared_ptr<const>)
┌───────────────────────────────▼──── src/media (FFmpeg, no Qt) ─────────────────┐
│ probeMedia  VideoDecoder  AudioDecoder   FrameRenderer  AudioMixer             │
│ MediaWriter  exportSequence  encoder selection   TestMedia (frame-code media)  │
└───────────────────────────────┬─────────────────────────────────────────────────┘
┌───────────────────────────────▼──── src/core (pure C++20) ─────────────────────┐
│ Time (ticks, FrameRate, mulDiv)  Model (Project/Asset/Sequence/Clip)            │
│ Timeline (magnetic edit engine, layout)  EditHistory  ProjectIO (JSON, atomic)  │
└─────────────────────────────────────────────────────────────────────────────────┘
 src/cli: vela-cli (headless probe / generate / export / verify)
```

Planned modules (later phases) attach at these seams:
- **Effects/Compositing (GPU):** replace the CPU `compositeOver` with a QRhi (Metal / D3D11 / Vulkan)
  compositor behind the same `FrameRenderer` interface. Preview and export keep sharing one path.
- **Cache:** a frame and thumbnail cache service with a memory budget, owned by media.
- **Platform layer:** `src/platform/{win,mac}` for hardware decode setup (D3D11VA / VideoToolbox),
  audio device quirks and file dialogs. Currently Qt and FFmpeg abstract all of these.
- **AI engine:** `src/ai`, a separate library, loaded on demand. It outputs only ordinary timeline edits,
  so its results are undoable.

## 3. Core model

- **Time:** `Ticks` = int64 at 705,600,000/s. Exact for all standard frame rates (incl. NTSC 1001-based)
  and sample rates (44.1k, 48k, ...). Stream time bases convert with 128-bit `mulDivRound`.
- **Sequence:** `primary` is the primary storyline, an ordered, gap-free vector of `Clip`.
  A position is derived (the sum of the preceding durations), so ripple happens automatically.
- **Clip:** `start` (the source in-point in source-local time), `duration`, and `anchored[]` connected clips.
  A connected clip has `lane ≠ 0` and an `offset` **in the parent's local time**.
  Therefore `timelineStart(child) = timelineStart(parent) + child.offset − parent.start`.
  The child is pinned to a media frame of its parent; this is the FCPXML model, so export/import maps 1:1.
- **Kinds:** `Media`, `Gap`, `Storyline` (a connected storyline with its own magnetic `spine`).
- **Edits:** `Timeline` methods are atomic, and on failure the sequence is unchanged. `Document::edit` wraps
  each call with an undo snapshot. Drag gestures re-apply the operation to the gesture's base state on
  every mouse move, so a drag commits as one undo step.
- **Undo:** snapshot-based (`EditHistory`, depth 200). Simple and exact. Memory is O(depth × sequence size).
  Revisit with command diffs if projects grow beyond ~10k clips.
- **Project file:** JSON with `format: "vela.project"` and `version`. Saves are atomic
  (temp file + fsync + rename/MoveFileEx). Asset paths are stored absolute and relative to the project.
  Loading falls back to the relative path, so a project folder moved together with its media still works.

## 4. Media and playback pipeline

- **Decode:** `VideoDecoder::frameAt(t)` returns the frame displayed at t (the last frame with pts ≤ t).
  It decodes sequentially and keeps a one-frame look-ahead. It seeks (to the keyframe before t, then
  decodes forward) only on backward jumps or jumps more than 3 s ahead. Conversion uses swscale with the
  correct BT.601/709/2020 matrix and range, scaled during conversion to the requested size (so preview
  renders at viewer resolution).
- **Audio:** `AudioDecoder` resamples to 48 kHz stereo float. Sample positions come from frame pts after
  every seek, so placement is sample-accurate (tested).
- **Render:** `FrameRenderer` resolves the layout at t, then draws clips in lane order (lowest first) with
  transform and opacity. Each instance owns a bounded LRU pool of decoders keyed by asset and position.
  `AudioMixer` does the same for audio.
- **Playback:** a video worker renders ahead into a bounded queue (8 frames). An audio worker mixes into a
  ring buffer (~250 ms). `QAudioSink` pulls from that buffer, and the device's processed time is the master
  clock. A 4 ms UI timer presents the newest due frame and drops late frames (counted). Scrubbing is
  coalesced: the latest request wins. Edits during playback swap the snapshot and re-render the queue.
- **Export:** `exportSequence` runs the same renderer and mixer per frame, so preview and export match.
  It encodes with the first encoder that opens from a platform list, supports cancel, reports progress
  and ETA, and deletes partial files.

### Encoder policy (LGPL)
| Codec | macOS | Windows |
|---|---|---|
| H.264 | h264_videotoolbox | h264_nvenc → h264_amf* → h264_qsv* → h264_mf |
| HEVC | hevc_videotoolbox | hevc_nvenc → hevc_amf* → hevc_qsv* → hevc_mf |
| ProRes 422/HQ | prores_videotoolbox → prores_ks | prores_ks |
| MPEG-4 Part 2 / FFV1 | native | native |
\* not compiled in the current vcpkg feature set (AMF and QSV are off); listed for future enablement.

## 5. Why not MLT (decision record)
- **Time model.** MLT positions are `int` frames at one profile frame rate. Our model needs exact
  rational time across mixed-rate sources and FCPXML interchange.
- **Magnetic timeline.** It doesn't map to MLT's track/playlist model. Kdenlive keeps its own model above
  MLT anyway.
- **Licensing.** Many useful MLT modules (qt6, plusgpl, vidstab, rubberband, Movit GPU effects) are GPL,
  which conflicts with keeping closed-source distribution possible.
- **Build.** MLT is not in vcpkg, and its Windows builds mostly target MSYS2/MinGW.
Reconsider only if the custom engine fails Phase 0/1 validation.

## 6. Threading rules
- Main thread: UI, `Document`, `QAudioSink`.
- Background work runs on dedicated threads (playback video/audio workers, export worker) or on the
  bounded `QThreadPool` (2 threads, for thumbnails). Never block the main thread on decode or encode.
- Threads share only immutable `Snapshot`s plus mutex-guarded queues. FFmpeg contexts are never shared
  between threads; each worker owns its own decoders.
- FFmpeg decoders use at most 8 threads each.

## 7. Platform separation
| Concern | Windows | macOS | Abstraction |
|---|---|---|---|
| Video encode HW | NVENC, Media Foundation | VideoToolbox | FFmpeg encoder names, runtime probing |
| Video decode HW | (Phase 1: D3D11VA) | (Phase 1: VideoToolbox) | FFmpeg hwaccel, software fallback |
| Audio out | WASAPI via Qt Multimedia | CoreAudio via Qt Multimedia | `QAudioSink` |
| GPU compositing | (Phase 2: D3D11 via QRhi) | (Phase 2: Metal via QRhi) | QRhi |
| Packaging | windeployqt, zip (installer later) | macdeployqt, ad-hoc codesign, hdiutil `.dmg` | scripts/ |
| File paths | UTF-16 ↔ UTF-8 (`pathFromUtf8`) | UTF-8 | `ProjectIO.h` helpers |
