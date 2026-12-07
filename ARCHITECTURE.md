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
| AI (Phase 3) | `vela_ai`: plain DSP/image analysis + whisper.cpp 1.8.6 (MIT) for speech, libebur128 (MIT) for loudness; models downloaded on demand and loaded only per job | On-device, permissive licenses, no idle memory | Cloud APIs (privacy); ONNX Runtime (MIT, too heavy for the current features; revisit for vision models) |

Technology validation (Phase 0) is recorded in TASKS.md T0-x with evidence. The engine runs on
FFmpeg directly. MLT was evaluated on paper but not prototyped; see RESEARCH.md for the reasons.

## 2. Module map

```
┌───────────────────────────── src/app (Qt Widgets) ─────────────────────────────┐
│ MainWindow  MediaBrowser  ViewerWidget  TimelineWidget  Inspector  ExportDialog │
│ Document (project, selection, undo/redo, gestures)   PlaybackEngine (threads)  │
│ AiPanel (AI jobs, worker thread)   ModelManager (Qt Network: downloads only)    │
│ ProxyManager (proxy jobs)  RenderQueue (+panel)  Shortcuts  Workspaces  Presets │
│ AngleViewer (multicam angles, worker thread)                                    │
└───────────────────────────────┬─────────────────────────────────────────────────┘
                                │ immutable Snapshot (shared_ptr<const>)
┌───────────────────────────────▼──── src/ai (no Qt) ─────────────────────────────┐
│ silence  scenes  loudness (libebur128)  highlights/reframe  speech (whisper.cpp)│
│ filler words  NL commands (rules)    → results are ordinary Timeline edits      │
└───────────────────────────────┬─────────────────────────────────────────────────┘
┌───────────────────────────────▼──── src/media (FFmpeg, no Qt) ─────────────────┐
│ probeMedia  VideoDecoder  AudioDecoder   FrameRenderer  AudioMixer  AudioFx    │
│ MediaWriter  exportSequence  encoder selection   TestMedia (frame-code media)  │
│ createProxy (proxy media, Proxy.h)  Stabilize (analysis + warp)  Plugins (C ABI)│
│ Sync (multicam: audio cross-correlation, timecode)                              │
│ TimeStretch (WSOLA, pitch-preserving)  TransportAudio (J/K/L shuttle audio)     │
└───────────────────────────────┬─────────────────────────────────────────────────┘
┌───────────────────────────────▼──── src/core (pure C++20) ─────────────────────┐
│ Time (ticks, FrameRate, mulDiv)  Model (Project/Asset/Sequence/Clip)            │
│ Timeline (magnetic edit engine, layout)  EditHistory  ProjectIO (JSON, atomic)  │
└─────────────────────────────────────────────────────────────────────────────────┘
 src/cli: vela-cli (headless probe / generate / export / verify / silence / scenes / loudness / transcribe)
```

Planned modules (later phases) attach at these seams:
- **Effects/Compositing (GPU):** replace the CPU `compositeOver` with a QRhi (Metal / D3D11 / Vulkan)
  compositor behind the same `FrameRenderer` interface. Preview and export keep sharing one path.
- **Cache:** a frame and thumbnail cache service with a memory budget, owned by media.
- **Platform layer:** `src/platform/{win,mac}` for hardware decode setup (D3D11VA / VideoToolbox),
  audio device quirks and file dialogs. Currently Qt and FFmpeg abstract all of these.
- **AI engine:** `src/ai` (`vela_ai`), see §8. It outputs only ordinary timeline edits, so its results
  are undoable.

## 8. AI module (`src/ai`, Phase 3)

`vela_ai` is a static library with no Qt dependency (links `vela_media`, `vela_core`, `vela_interchange`,
libebur128 and whisper.cpp). The editor works fully without it being used; nothing runs in the background.

| Feature | Header | How it works | Edit it produces |
|---|---|---|---|
| Silence detection / Remove Silence | `Silence.h` | Timeline mix (AudioMixer, 16 kHz mono, streamed in 1 s chunks) → 20 ms RMS windows → runs below −40 dBFS for ≥ 0.6 s, minus 0.1 s padding per side (none at the timeline ends), snapped inward to frames | `removeRanges`: `Timeline::removeRange` from last to first, inside one `Document::edit` |
| Scene cuts / Detect Scenes | `Scenes.h` | Sequential decode at 64×36; difference = ½(mean abs RGB diff + soft-binned luma histogram χ²); cut if ≥ 0.12, ≥ 3× the local median (±15 frames), persistent (frame i+1 also differs from i−1, rejects flashes), ≥ 0.5 s apart. Constant memory (3 frames) | `applySceneCuts`: `bladeClip` at the timeline times (retime-aware media→timeline mapping) |
| Loudness / Normalize | `Loudness.h` | libebur128 integrated loudness (gated, BS.1770) of the 48 kHz mix (optionally only selected clips, others muted in a copy); gain = target − measured, reduced so the **sample** peak stays ≤ −1 dBFS (not an oversampled true peak) | `applyGainDb`: adds the gain to `volumeDb` and every volume keyframe |
| Highlights / Create Short | `Highlights.h` | Fixed windows (5 s) scored 0.5·audio activity + 0.3·motion + 0.2·scene changes (FrameRenderer at 64×36, 4 fps); best windows up to the target, chronological. The source sequence is copied and everything else ripple-deleted, so effects/titles/retime carry over. Each primary video clip gets the fill scale for 1080×1920 and `positionX` keyframes from a motion centroid (frame differencing at 96×54, saliency fallback), zero-phase smoothed and speed-limited | A **new sequence** (fresh ids) added with `Document::addSequence` |
| Speech → captions | `Transcribe.h` | whisper.cpp; audio as 16 kHz mono (AudioDecoder for files, AudioMixer for the timeline). The model is loaded at the start of a job and freed at its end (RAII); token timestamps grouped into words; progress, cancel (encoder-begin + abort callbacks), GPU→CPU fallback | `addCaptions` (Srt.h) on a new top lane |
| Filler words | `Transcribe.h` | Conservative rules on the transcript words (en: um/uh/…; "like", "you know" only set off by commas; ko: 음/어 always, 그/저기/뭐/아 only with a pause mark or repeated); user reviews a checkbox list | `removeRanges` of the padded word ranges |
| Natural-language commands | `Commands.h` | Local keyword + number/unit rules (Korean, English); no network, no ML | Dispatches to the features above, speed (`setSpeed`) and fades (audio fade + opacity keyframes) |

**Threads.** The UI (`AiPanel`) runs analysis on a `std::thread` with a window-modal progress dialog
(Cancel); the worker only reads an immutable `Snapshot`. Results are applied on the main thread. No
`thread_local` objects own FFmpeg or whisper contexts (see BUGS.md, Windows loader lock).

**Models.** `ai::whisperModels()` is the catalog (tiny/base/small multilingual, exact sizes and the SHA-256
published by Hugging Face). `ModelManager` (app, Qt Network) downloads one only after the user confirms in a
dialog, to `<AppData>/models/<file>.part`, checks size and SHA-256, then renames it into place. No automatic
downloads, no telemetry; media never leaves the machine. Speech controls are disabled with the reason as a
tooltip when no model is installed.

**Sequences.** A project can hold several sequences (Create Short adds one). `Document` keeps one undo
history per sequence id; `setActiveSequence` switches (View > Sequences, or the timeline toolbar combo).

**Backends.** macOS: ggml Metal (vcpkg `metal` feature), CPU fallback if Metal cannot initialise. Windows:
ggml CPU backend. The vcpkg ggml port disables AVX/AVX2/FMA (portable baseline), so recognition on x64 is
slower than whisper.cpp's native builds (measured: tiny model, 11 s of speech in ~5 s on the dev PC).

## 3. Core model

- **Time:** `Ticks` = int64 at 705,600,000/s. Exact for all standard frame rates (incl. NTSC 1001-based)
  and sample rates (44.1k, 48k, ...). Stream time bases convert with 128-bit `mulDivRound`.
- **Sequence:** `primary` is the primary storyline, an ordered, gap-free vector of `Clip`.
  A position is derived (the sum of the preceding durations), so ripple happens automatically.
- **Clip:** `start` (the source in-point in source-local time), `duration`, and `anchored[]` connected clips.
  A connected clip has `lane ≠ 0` and an `offset` **in the parent's local time**.
  Therefore `timelineStart(child) = timelineStart(parent) + child.offset − parent.start`.
  The child is pinned to a media frame of its parent; this is the FCPXML model, so export/import maps 1:1.
- **Kinds:** `Media`, `Gap`, `Storyline` (a connected storyline with its own magnetic `spine`), `Title`,
  `Compound`.
- **Compound clips (fcp-behavior.md §3.2):** definitions are project-level and shared:
  `Project::compounds` maps an id to a `Sequence` (id = key, name = the compound's name, its own format,
  primary storyline and markers). A `ClipKind::Compound` clip refers to one by `compoundId`; its `start` /
  `duration` are in compound time (local 0 = the compound's first frame), exactly like media time, so it
  trims, slips, splits, connects and carries connected clips like a media clip. Its "media limits" are
  `[0, compoundDuration(def))` (the contents' extent, connected clips included), computed by `Timeline`
  itself when it is given the project's `CompoundMap`. Operations (`Timeline`): `createCompound` (a
  contiguous primary range moves inside unchanged with its connected clips; or connected clips, kept at
  their positions and lanes above a gap inside, the compound connected on the nearest lane),
  `breakApartCompound` (the clip's visible window of a fresh-id copy of the contents replaces it at the same
  position; connected clips of items outside the window survive if they overlap it; the definition is kept),
  `breakApart` (storyline or compound, one command), `referenceNewParentClip` (instance gets a copied
  definition with fresh ids). **Recursion guard:** append/insert/overwrite/connect into a definition refuse
  any clip tree that reaches that definition (`compoundContains`, also through other compounds; nesting
  deeper than `kMaxCompoundDepth` = 16 counts as a cycle); project files with a cycle are rejected.
  **Shared edits:** editing a definition changes every instance. `syncCompoundInstances` (run by
  `Document::touch` after every change, including undo) makes instances whose end was at the old contents'
  end follow the new end and clamps instances past a shorter end (FCP: the parent grows/shrinks with its
  contents). Definitions are only added by edits (never removed), so per-sequence snapshot undo stays
  correct; unused ones are pruned when a project is loaded.
- **Navigation:** `Document` keeps a stack of opened compounds; `Document::sequence()` is the innermost one
  (the timeline, Inspector and all edits work on it), and `Snapshot::compoundId` makes playback, scopes, AI
  analysis and export use it too. Undo histories are keyed by the edited sequence's id, so a compound's
  contents have their own history. Double-click (or Clip > Open Compound Clip) opens; the timeline toolbar's
  Back button / breadcrumb or Ctrl+[ returns.
- **Multicam clips (fcp-behavior.md §3.4):** `Project::multicams` maps an id to a `Multicam` definition:
  ordered angles, each one asset placed in multicam time by a sync `offset` (multicam time of the asset's local
  0; normalised so the earliest angle starts at 0), and the `duration` covering all angles. A
  `ClipKind::Multicam` clip refers to it by `multicamId`; its local time is multicam time (so it trims, slips,
  splits and connects like a media clip, limits `[0, duration)`), and the *clip* holds the active
  `videoAngle` / `audioAngle`. An angle cut is therefore a blade plus an angle change on the right part
  (`cutAndSwitchAngle`), exactly FCPXML's model (each `mc-clip` has its own `mc-source`s), and it is undone by
  the ordinary per-sequence snapshot. Definitions are only added by edits (`createMulticam`), never removed
  by them; unused ones are pruned on load (`pruneUnusedMulticams`). Format version 4 when present.
- **Retiming:** constant speed `mediaTime(l) = mediaAnchor + (l - retimeAnchor) * speed`. **Speed ramps:**
  `Clip::speedRamp` lists constant-speed segments `{begin (local), speed >= 0}`; when present, media time is
  `mediaAnchor` plus the integral of the speed from the first segment's begin (each whole segment adds
  `mulDivRound(length, num, den)`, so a boundary is exact to ±0.5 tick per segment). Segment edits first
  normalise the ramp to the visible range (first segment at `start`, picture unchanged). Changing a segment's
  speed keeps its media (length × old/new, whole timeline frames; the rounding moves later media by less than
  one frame × speed) and ripples; holds keep their length. **Preserve Pitch:** `Clip::preservePitch` (default
  on) makes the mixer time-stretch forward-retimed audio instead of resampling it (see Audio pipeline).
  **Reverse (B-029):** `mediaTime` is the continuous
  position and `mediaSpan` the interval it covers; a reverse clip traverses its span as (a, b], so
  `displayTime(l, mediaRate)` returns the start of the media frame containing `mediaTime(l) - 1 tick` — the
  first frame of a reversed clip is the span's last frame and its last frame the span's first.
- **Blend modes:** `ClipSettings::blendMode` (Normal, Multiply, Screen, Overlay, Add, Darken, Lighten,
  Difference, Soft Light), stored by stable name (`"soft-light"`), absent = normal.
- **Edits:** `Timeline` methods are atomic, and on failure the sequence is unchanged. `Document::edit` wraps
  each call with an undo snapshot. Drag gestures re-apply the operation to the gesture's base state on
  every mouse move, so a drag commits as one undo step.
- **Undo:** snapshot-based (`EditHistory`, depth 200). Simple and exact. Memory is O(depth × sequence size).
  Revisit with command diffs if projects grow beyond ~10k clips.
- **Project file:** JSON with `format: "vela.project"` and `version` (2; 3 only when the project has
  compound definitions, stored in a top-level `compounds` array in the sequence format, so projects without
  them stay readable by version-2 builds; both load; 4 with multicam clips or speed ramps; 5 only when a clip
  has Preserve Pitch turned off, stored as `"preservePitch": false` — absent means on, so every older file
  loads with it on, and a version-4 build cannot drop the setting by re-saving). Saves are atomic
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
  transform, opacity and blend mode. Each instance owns a bounded LRU pool of decoders keyed by asset and position:
  a clip takes the decoder of its file positioned nearest before its source time; a decoder more than 2 s away is
  seeked, unless it served a clip in the previous frame and another clip of this frame reads the same file (then
  another decoder is opened, so layers and dissolves of one file keep sequential streams).
  `AudioMixer` does the same for audio.
- **Compositing:** straight (non-premultiplied) alpha throughout. Over an opaque backdrop in Normal mode the
  integer lerp of earlier versions is used unchanged (bit-identical); otherwise the exact W3C "source over"
  with the backdrop's alpha: Cs' = (1 − αb)·Cs + αb·B(Cb, Cs), αo = αs + αb(1 − αs),
  Co = (αs·Cs' + αb(1 − αs)·Cb) / αo, with the separable blend functions B of the W3C Compositing spec
  (Soft Light: the W3C formula). Both the 1:1 path and the scaled/rotated (bilinear) path use it.
- **Compound clips:** `drawClip` renders the definition's storyline at the clip's local time into a
  transparent canvas at the clip's decode size (`renderInto`, recursive, depth ≤ `kMaxCompoundDepth`), then
  applies the clip's own effects (e.g. masks) and transform/opacity/blend like any picture. An unchanged
  compound over black is pixel-identical to its contents (tested). `AudioMixer::mixSequence` mixes a
  sequence without the master bus; a compound clip's source audio is the mix of its contents at its local
  time (recursive), followed by the clip's own audio effects, volume, fades and crossfades. Effect state is
  keyed per instance path (top-level clips keep their clip id), and scratch buffers are per nesting level.
- **Shape masks:** video effects `mask-rect` / `mask-ellipse` (Effects.cpp; centre, size, rotation, feather,
  invert, all animatable) multiply the clip's alpha by a coverage computed from a signed distance to the
  shape (exact for rectangles, first-order for ellipses) with a linear ramp of `feather × frame height`
  pixels centred on the edge (≥ 1 px).
- **Playback:** a video worker renders ahead into a bounded queue (8 frames). An audio worker mixes into a
  ring buffer (~250 ms). `QAudioSink` pulls from that buffer, and the device's processed time is the master
  clock. The device position only moves once per backend period (WASAPI: 2048-sample steps), so between
  updates the clock advances with the wall clock (at most ~1.25 observed steps, never backwards; every
  update re-anchors it on the audio position). A 4 ms UI timer presents the newest due frame and drops late
  frames (counted); the playhead/timecode follow presented frames (fallback every 40 ms). Scrubbing is
  coalesced: the latest request wins. Edits during playback swap the snapshot and re-render the queue.
  Without an audio device the clock is a monotonic timer, and the ring is still filled by the audio worker
  and drained at the wall-clock rate, so the mixer path (and the level meters) run the same way.
- **Shuttle audio (J/K/L, any rate):** the audio worker renders through `TransportAudio` (media, no Qt):
  output sample j plays timeline sample `start + rate·j`. 1x is the plain mix; 0 < rate ≤ 4 is the sequential
  mix time-stretched by the WSOLA `TimeStretcher` (normal pitch); faster forward speeds play 70 ms Hann grains
  (50 % overlap) mixed at the current position at 1x pitch ("scrub"); reverse plays the same grains with
  reversed content (at −1x exactly the reversed mix), up to −4x from a cache mixed backwards in 1 s blocks.
  Above 1x the video worker renders every n-th frame, n = ⌈|rate| × fps / 60⌉ (the display rate).
  Scrub grains and reverse blocks are random-access mixes whose clip effect pre-roll is capped at 50 ms
  (`AudioMixer::setPrerollLimit`). The device consumes output at 1x, so the clock is
  `play start + rate × heard output time` (`heardTicks()`: consumed minus device buffer, smoothed as above);
  the meters tag blocks with output samples, so they show what is playing at any rate.
- **Export:** `exportSequence` runs the same renderer and mixer per frame, so preview and export match.
  It encodes with the first encoder that opens from a platform list, supports cancel, reports progress
  and ETA, and deletes partial files.

### Multicam rendering, audio and sync
- **Render/mix:** `drawClip` decodes the active video angle's asset at `local - offset` (nothing is drawn
  outside the angle's recording; proxies apply as usual); `AudioMixer::readSource` reads the audio angle's
  asset at the same media time (silence outside). The clip's own effects, transform, volume, fades and
  transitions apply on top, like any media clip. Preview and export share this path.
- **Sync** (`media/Sync.h`, no Qt): audio of each angle decoded at 4 kHz mono (`AudioDecoder`, swresample's
  anti-aliasing), first `maxLag + window` seconds (default 60 + 120 s). `estimateLag`: mean removed, one
  zero-padded radix-2 complex FFT product gives the correlation for every lag, prefix sums of squares the
  overlap energies; score `r(L) = Σ b[n]a[n−L] / √(Σb²·Σa²)` over the overlap, lags with less than
  `minOverlap` (2 s) ignored, best lag within ±maxLag. Angle i's offset is `−lag` relative to angle 1
  (resolution 0.25 ms). A score below 0.2 or a runner-up within 0.05 adds a "weak match" note; angles without
  audio stay at 0 with a note. Timecode sync parses each file's start timecode (`MediaInfo::timecode`: the
  video stream's, a tmcd stream's or the container's tag) at its own frame rate. Memory: two complex<double>
  arrays of the next power of two ≥ both lengths (≤ 2^21 points ≈ 64 MB at the defaults).
- **Angle Viewer** (`app/AngleViewer`): a tool window; one worker `std::thread` owns one `VideoDecoder` per
  angle file (proxy first; hardware decoding where available, 2 decoder threads; at most max(8, angles in the set),
  LRU; reset on project change; all closed when the viewer is hidden), renders the angles of the multicam clip at
  the presented frame at the cell size into `QImage`s and hands each angle to the GUI thread with a queued call as
  soon as it is decoded (a per-angle request generation keeps newer images). A set is always finished; the newest
  waiting request is taken next (older ones are dropped unprocessed); while playing, requests are throttled to
  ≤ 15/s. Clicks and 1–9 emit `angleActivated`;
  `MainWindow::switchToAngle` performs `cutAndSwitchAngle` / `switchAngle` through `Document::edit`.

### Proxy media
- **Model:** `Asset::proxyPath` (absolute; saved with a `proxyRelativePath` so a moved project folder finds
  its `<project>.vela-proxies` folder again). No project format bump: older builds ignore the keys.
  Relinking an asset drops its proxy reference (it was made from the previous file).
- **Generation** (`media/Proxy.h`, no Qt): decode the original with `VideoDecoder` at half the display size and
  write frame *n* = the source frame displayed at *n*/rate at pts *n* with `MediaWriter` (video only, `.mov`,
  ~0.5 s GOP for scrubbing). Frame count = ceil(duration / frame duration), so frame rate, duration, start
  (local time 0) and every frame code match the original (tested at 30 and 29.97 fps, every codec of the
  plan). Codec plan: macOS ProRes 422 Proxy (`prores_videotoolbox` → `prores_ks`), then H.264 platform
  encoder, then MPEG-4 Part 2 (qscale 2). Temporary file + rename; cancel/failure leaves nothing.
- **Jobs** (`app/ProxyManager`): a FIFO with one worker `std::thread` at a time (bounded), progress in an atomic
  polled by a 100 ms timer, cancel flag. Results are applied on the UI thread through
  `Document::setAssetProxy` (not an undo step; marks the project modified) only if
  `Document::projectEpoch()` is unchanged, otherwise the file is discarded.
- **Preview:** `FrameRenderer::setUseProxies` (set by `PlaybackEngine::setUseProxies` from the View menu /
  viewer combo). Decoder-pool entries are keyed by asset **and file**; a proxy that cannot be opened is
  remembered and the original is used (retried ~300 renders later). Each `render()` closes proxy decoders
  that are no longer wanted (preview off, proxy removed or replaced), so Windows can delete the file;
  `ProxyManager` retries deletions until then. Only video comes from a proxy: `AudioMixer` always reads the
  original. Export never enables proxies.

### Render queue
`app/RenderQueue` holds jobs {snapshot, settings, status, progress, ETA}. Queuing captures the current
immutable `Snapshot` (`shared_ptr<const>`), so later edits never change a queued job. Jobs run sequentially on
one worker `std::thread` calling `exportSequence` (same renderer/mixer as preview, originals only); progress
is an atomic polled by a 100 ms UI timer, cancel is a flag checked per frame (partial files deleted by
`exportSequence`). A finished job drops its snapshot. Two pending jobs may not write the same file. Closing
the window with unfinished jobs asks: wait (modal progress, can stop waiting), cancel them, or keep working;
destroying the queue cancels and joins. `RenderQueuePanel` (a tool window) shows the jobs; the status bar
shows a compact progress bar.

### Color curves and hue/saturation
- **Curves** (`curves` effect): control points live in `Effect::data` as compact JSON
  (`{"m":[[x,y],...],"r":...,"g":...,"b":...}`, absent channel = identity; `parseCurves` / `curvesToJson`,
  4-decimal values, at most 16 points per curve). Each curve is a monotone cubic Hermite through the points
  with Fritsch–Carlson (PCHIP) tangents: weighted harmonic mean of the neighbouring secants, zero at local
  extrema, then the α²+β² ≤ 9 limit, so monotone points never overshoot; constant outside the end points.
  Per frame, out = C_channel(M(x)) is baked into three 256-entry tables (`mix` blends with the input).
- **Curve editor** (`app/CurveEditor`): channel combo, Reset, canvas. A drag is one `Document` gesture
  (`beginGesture` on press, `previewGesture` per move for live preview, `commitGesture` on release, cancelled
  if nothing moved); add/remove/reset are single `edit`s. The canvas accepts `ShortcutOverride` for
  Delete/Backspace while a point is selected (so the window's Delete does not remove the clip).
- **Hue/Saturation** (`hue-sat`): per-pixel HSL; selection weight = (1 − smoothstep(range, range+softness,
  hue distance)) × chroma ramp; hue shift, saturation multiplier and lightness offset are scaled by it.
  Unselected pixels stay bit-identical. Row-parallel on the worker pool.

### Video stabilization (`media/Stabilize.h`)
- **Analysis** (own implementation; FFmpeg's vidstab is GPL and deshake is not used): the clip's media range
  plus 1 s handles is decoded on a worker thread (own `VideoDecoder`, software) at ≤ 256×256, converted to
  luma. Per frame pair: phase correlation (radix-2 FFT, normalised cross-power spectrum, parabolic sub-pixel
  peak) on a Hann-windowed centre square (≤ 128²) gives the global shift; a 4×3 grid of 64² blocks is
  correlated around it; a weighted (peak height) least-squares fit of translation + small rotation, one
  outlier-rejection pass. Flat frames (peak < 0.03) count as no motion.
- **Data:** `Effect::data` = JSON header (asset id, media frame rate, start media time, aspect, frame count)
  plus base64 int16 per frame (dx, dy in 1/8192 frame heights, angle in 1e-5 rad): ~8 characters per frame
  (~140 KB for 10 minutes at 30 fps). Indexed by **media time** (`applyEffects(..., mediaTime)` from
  `drawClip`, so retimed clips stay correct). Frames outside the analysed range: identity.
- **Rendering:** camera path = cumulative motion; Gaussian smoothing (σ = smoothness × 2 s, truncated and
  renormalised at the ends); correction = smoothed − path; auto zoom = the smallest zoom (bisection, ≤ 3×)
  for which every corrected frame of the range covers the output; total zoom × (1 + extra zoom). The tables
  are cached per (data, smoothness, rotation, aspect) (4 entries). The warp is an inverse-mapped bilinear
  resample split by rows over the worker pool (bit-identical for any thread count); uncovered pixels become
  transparent.
- **App:** `StabilizeAnalyzer` (Inspector-owned; one job, worker `std::thread`, 100 ms poll, cancel flag);
  the result is applied with `Document::edit("Analyze Stabilization")` only if the project epoch, clip and
  asset are unchanged. The Inspector shows whether the data is current (same asset, covers the clip's media
  span), partial, for other media, or missing.

### Title animation
`TitleSettings::animIn/animOut` (+ durations; project keys only written when used) are evaluated by
`titleAnimationAt` at render time from the clip-local time: opacity (fade), offset (slides), scale about the
title anchor, and a visible-character count (typewriter). The renderer composes the animation transform with
the clip transform; the rasterizer (`TitleRasterizer(settings, w, h, visibleChars)`) lays out the full text
and draws only the first N code points (line breaks not counted), so revealed characters never move. The
title cache is keyed by settings, size and visible count.

### Video effect plug-ins (`media/PluginApi.h`, `media/Plugins.h`, docs/plugins.md)
A versioned C ABI: `vela_plugin_entry(host_version)` returns static descriptions (id, name, category,
parameter specs, `apply(user_data, VelaImage*, values, count, time)`). `loadPluginsFrom` (LoadLibraryExW with
`SEM_FAILCRITICALERRORS`, or dlopen) validates and registers each effect as `plugin:<id>` into the effect
registry, which reserves capacity up front so registration never moves existing entries (`findEffect`
pointers stay valid). Loading happens once at startup (app `main`, before any window; CLI render commands
from `<exe>/plugins` and `VELA_PLUGIN_PATH`); libraries are never unloaded. `applyEffect` calls the plug-in
on the frame (host-evaluated, clamped parameter values) and restores the input if it returns non-zero.
apply() may run concurrently on several renderer threads and must be reentrant and deterministic. Unknown
effect types (plug-in missing) render as no-op with one stderr warning per type; `unknownVideoEffectTypes`
lets the app warn on open. Example: `examples/plugins/invert` (`VELA_BUILD_EXAMPLE_PLUGINS`, output in
`<build>/example-plugins`, not shipped).

### Preferences (app, QSettings per user)
- **Shortcuts** (`Shortcuts.h`): every menu action is registered after the menus are built (id =
  "Menu/Submenu/Command" from the original text); defaults are the built-in keys; only overrides are stored
  (`shortcuts/overrides`, JSON). One key never maps to two actions: assignments that conflict are refused or
  swapped (the other command gets this command's previous key); imported presets with duplicates are
  rejected whole; a stored set with duplicates resets to the defaults.
- **Workspaces** (`Workspaces.h`): panel visibility (browser, Inspector, scopes, meters), browser tab and the
  three splitters. Built-ins use proportions of the current window; user workspaces store
  `QSplitter::saveState` (`workspaces/user`).
- **Presets** (`Presets.h`): export presets (codec, size, bitrate, audio) and effect presets (the
  `effectChainToJson` format of `ProjectIO.h`; keyframe times stored relative to the clip's first frame and
  re-based on the target clip; applying appends the effects, one undo step).

### Audio pipeline
`AudioMixer::mix(startSample, frames)` (media, no Qt) is the only audio renderer; playback (1024-sample
chunks), export (one video frame per call), AI analysis and tests all call it. Per call:

1. **Layout:** every audible clip overlapping the region (primary, connected, storylines) becomes a span;
   primary transitions extend both neighbours over the transition region.
2. **Per clip:** decode (`AudioDecoder`, 48 kHz float, sample-accurate) → retime (Preserve Pitch: WSOLA time
   stretching, see below; off, reverse or 100 %: linear resampling) →
   **clip audio effects** (`Clip::audioEffects`, `media/AudioEffects.h`) → volume (incl. keyframes),
   edge fades, equal-power transition crossfades → sum.
3. **Master bus:** peak limiter at −1 dBFS (instant attack, 50 ms release, stereo-linked) when
   `Sequence::masterLimiter` (default on; Sequence Settings), then a hard clip to ±1 as the final safety.

**Audio effects** (`AudioEffects.h/.cpp`): a registry like the video one (`AudioEffectSpec` with parameter
ranges/defaults; parameters are ordinary animatable `EffectParam`s in clip-local time) and stateful
processors: 3-band parametric EQ (RBJ low shelf / peak / high shelf biquads, per channel, double precision),
12 dB/oct Butterworth high-/low-pass, feed-forward compressor (stereo-linked peak detector with instant attack
and the release time, 6 dB soft knee, attack-smoothed gain, makeup), brick-wall limiter without look-ahead
(instant-attack peak follower: no sample above the ceiling), spectral-gating noise reduction, gain and
equal-power pan (−3 dB law, unity at the centre).

*State and determinism.* Filters need history across `mix()` calls, so each mixer owns one `AudioFxChain`
per clip id (rebuilt when the list of enabled effect types changes; parameter edits keep the state). A
chain is a pure function of its input stream since its last reset; parameters are evaluated at control
points every 32 samples counted from that reset (keyframes are not stepped per call), so the output is
identical whatever the chunk size (tested bit-exact for 1–2.5 s regions in one call vs random chunks).
The mixer tracks where each chain's stream continues (timeline sample + clip-local time). Any other start
— a seek, the first use, an edit that moved the clip — resets the chain and **primes** it with the clip
audio preceding the start (up to the chain's `preroll()`: ~1.2 s for noise reduction, 1 s for dynamics,
50 ms for filters), never earlier than where the clip's audio stream begins (its first sample or the
transition pre-roll), which is also where uninterrupted rendering starts. A seek therefore gives the same
output as playing through (tested within 1e-3 for EQ + compressor); for noise reduction the estimate
window phase can differ, so seeking gives a very close but not bit-identical result. Chains of clips not
rendered in a call are dropped (bounded memory). Processing allocates nothing per call except on a reset
(preroll buffer reuse) or a rebuild.

*Latency.* The noise reducer (STFT 1024 / hop 256, periodic Hann analysis and synthesis windows, overlap-add)
delays its output by exactly 1024 samples. `AudioFxChain::latency()` sums processor latencies; the mixer
reads the clip that many samples **ahead** and feeds the chain, so the output is sample-aligned with the
timeline (tested: noise reduction at amount 0 reproduces the dry mix within 1e-4 at the clip start, after a
seek and with playback/export chunking). Effects after a latent one evaluate their keyframes at the
correspondingly earlier time. At a clip's end the look-ahead reads the media handle (or silence).

*Noise reduction.* Per channel; the noise power per bin is tracked adaptively by minimum statistics (minimum of
the recursively smoothed periodogram, α = 0.85, over 8 sub-windows of ~0.15 s ≈ 1.2 s, bias factor 2).
Bins whose power exceeds the noise by less than 3–12 dB (`sensitivity` 0..1) are attenuated by up to
24 dB × `amount`; the gate mask is dilated by one bin (protects tonal peaks) and released over ~40 ms
(less musical noise). The estimate needs pauses: a sound that is continuously present for longer than the
window is treated as noise, and the first ~1 s of a clip has no noise estimate yet (it learns from the
quietest frames). Measured: tone bursts in white noise, SNR +14.5 dB, tone level within 0.01 dB.

**Time stretching (Preserve Pitch, `media/TimeStretch.h`).** Own WSOLA implementation (no Rubber Band, GPL;
no SoundTouch). Frames of N = 1024 samples at 48 kHz (21.3 ms; scaled with the rate), periodic Hann window,
hop H = N/2 (windows sum to exactly 1), search radius D = 384 (8 ms). Frame k covers output
[kH, kH + N) and is centred on output sample kH + H: its nominal source start is `map(kH + H) − H`, so the
content latency is zero. The shift δ ∈ [−D, D] maximises the normalised cross-correlation of the frame's
first half with the previous frame's natural continuation (channels summed: every channel splices at the
same point, no stereo smear), minus a 1e-3·|δ|/D tie-break towards 0 and a penalty (up to 2) for skipping
source samples louder than the overlap beyond the nominal advance (keeps short transients at ≤ 2x). Search
is direct (prefix-sum energies, 8-lane dot products). Position bound (no drift, nothing accumulates): output
sample j carries content from within |1 − speed|·H + D source samples of `map(j)`, i.e. ≤ 9.3 ms at 2x
(measured 4.0–4.8 ms over 20 s) and ≤ 26.7 ms at 0.5x (measured 10.7 ms: transients sound early in slow
motion, at frame edges). Above ~4x the source frames no longer overlap: grain skipping, still pitch-correct.
*In the mixer* each pitch-preserved clip instance has a `StretchEntry` (stretcher + its own `AudioDecoder`,
so the media is read as one contiguous stream; the decoder of an ended entry is kept in a spare list of 4 for the
next clip of the same file, with a fresh codec state, so a cut does not reopen the file); `map(j) = mediaTime(anchorLocal + j samples)` in samples, so
constant speeds and every ramp segment (continuous mapping across boundaries) use the exact retime math;
holds are zeroed. Consecutive calls continue the stretcher (output identical for any chunking, tested
bit-exact); any other start (seek, first use, an edit that moved the clip) re-anchors it at that position:
same positions, pitch and level as uninterrupted rendering, but different splice points (tested bounds: burst
onsets within 10 ms, tone within 1 %, 20 ms tone RMS within 1.5 dB; two seeks to one position are identical).
Entries not rendered in a call are dropped. Reverse clips keep linear resampling (pitch follows |speed|).
Measured (`vela-cli bench`, PERFORMANCE.md): one stretched stereo clip mixes at 129x realtime, four at 35x.

**Level meters.** The playback audio worker measures every output 256-sample block (peak and sum of squares
per channel, tagged with its output sample since the play start) into a bounded, mutex-guarded queue. A 30 Hz timer on the
main thread reports only blocks the audio clock says have been heard (device position minus its buffer),
so the meter moves with the sound: peak since the previous report and RMS over 300 ms, as
`PlaybackEngine::levelsChanged` / `levels()`. `AudioMeter` (app) draws −60..0 dBFS bars with peak hold
(1.5 s) and a latching clip indicator (≥ −0.1 dBFS, click to reset); it paints only on the GUI thread.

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
- Background work runs on dedicated threads (playback video/audio workers, export worker, one proxy worker,
  one render-queue worker) or on the bounded `QThreadPool` (2 threads, for thumbnails). Never block the main
  thread on decode or encode.
- Threads share only immutable `Snapshot`s plus mutex-guarded queues. FFmpeg contexts are never shared
  between threads; each worker owns its own decoders.
- FFmpeg decoders use at most 8 threads each; colour conversion (swscale) is sliced over up to 8 threads
  per context (bit-identical to single-threaded).
- Per-pixel work (compositing, transitions, effects) runs on one shared bounded worker pool in `vela_media`
  (`Parallel.h`: min(hardware threads, 8) − 1 workers plus the calling thread; joined at process exit).
  Rows/columns are split so each pixel gets the serial arithmetic: output never depends on the thread count.
- Export renders on its own thread up to 3 frames ahead of conversion/encoding (same frames, same order).

## 7. Platform separation
| Concern | Windows | macOS | Abstraction |
|---|---|---|---|
| Video encode HW | NVENC, Media Foundation | VideoToolbox | FFmpeg encoder names, runtime probing |
| Video decode HW | (Phase 1: D3D11VA) | (Phase 1: VideoToolbox) | FFmpeg hwaccel, software fallback |
| Audio out | WASAPI via Qt Multimedia | CoreAudio via Qt Multimedia | `QAudioSink` |
| GPU compositing | (Phase 2: D3D11 via QRhi) | (Phase 2: Metal via QRhi) | QRhi |
| Packaging | windeployqt, zip (installer later) | macdeployqt, ad-hoc codesign, hdiutil `.dmg` | scripts/ |
| File paths | UTF-16 ↔ UTF-8 (`pathFromUtf8`) | UTF-8 | `ProjectIO.h` helpers |
