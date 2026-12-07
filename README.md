# Chan

> The app is called **Chan** (the codebase, CLI `vela-cli` and project files `.vela` keep the
> internal name Vela).

A cross-platform professional video editor with a magnetic-timeline workflow, built with C++20,
Qt 6 and FFmpeg (LGPL). It is developed on Windows, and its primary release target is macOS on
Apple Silicon.

> Status: **Development Complete, macOS Build Complete** (Phases 0–3; CI green on Windows x64 and
> macOS arm64). Not yet run on a real Mac. See `FINAL_REPORT.md` (verification report, Korean),
> `docs/USER_MANUAL.md` (user manual, Korean), and `TASKS.md` for per-feature evidence.

Vela is an independent project. It is inspired by public descriptions of Final Cut Pro's editing
workflow and contains no Apple code or design assets. "Final Cut Pro" is a trademark of Apple Inc.

## Install (macOS, Apple Silicon)
Paste into Terminal (installs or updates to the latest release, no Gatekeeper prompt):
```
curl -fsSL https://raw.githubusercontent.com/jiwon2885/vela-editor/main/scripts/install-macos.sh | bash
```

## Features (current)
- **Magnetic timeline:** a gap-free primary storyline, gap clips and connected clips that stay attached
  to their parent's media frames.
- **Edits:** Append (E), Insert (W), Connect (Q), Overwrite (D), Blade (Ctrl+B / B tool),
  Delete (ripple), Replace with Gap (Shift+Del), and ripple trim, roll, slip and slide (T tool).
- **Timeline:** snapping (N), zoom, markers (M), and undo/redo for every edit.
- **Interface motion:** after edits clips glide to their new place (painting only: clicks and keys always use
  the final layout), smooth zoom/scroll, trackpad pinch and pixel scrolling; View > Interface Animations turns it off.
- **Compound clips:** New Compound Clip (Alt+G) from storyline or connected clips, double-click to open and
  edit the contents (Back button / Ctrl+[ returns), shared by every instance; Reference New Parent Clip;
  Break Apart Clip Items (Ctrl+Shift+G, also for storylines). Exported/imported as FCPXML `ref-clip`.
- **Multicam:** Clip > New Multicam Clip… syncs the clips selected in the browser as angles (by audio
  waveform, start timecode or clip start). Cut to an angle at the playhead with 1–9 (Alt+1–9 switches the whole
  clip), or click it in the Angle Viewer (View > Angle Viewer, Ctrl+Shift+7), which shows every angle while
  you play; switch video and audio together or separately. FCPXML `mc-clip` export/import.
- **Speed ramps:** Clip > Retime > Blade Speed (Shift+B) splits a clip's speed into segments; set each
  segment's speed (or a 0 % hold) in the Inspector's Ramp mode, or use Speed Ramp to 0 % / 50 % / 200 %.
- **Preserve Pitch:** retimed audio keeps its pitch (own WSOLA time stretching, on by default; Inspector or
  Clip > Retime > Preserve Pitch). J/K/L shuttle is audible at every speed: time-stretched up to 4x,
  pitch-correct scrub grains above, reversed audio for J.
- **Compositing:** blend modes per clip (Normal, Multiply, Screen, Overlay, Add, Darken, Lighten,
  Difference, Soft Light) and rectangle/ellipse shape masks (animatable, feathered, invertible).
- **Color curves:** master (RGB) and per-channel red/green/blue curves (monotone cubic, no overshoot) edited in
  the Inspector's curve editor: drag points (one undo step, live preview), double-click to add, right-click or
  Delete to remove, Reset per channel. **Hue/Saturation (hue range):** shift hue, saturation and lightness of
  one hue range with a soft falloff (animatable).
- **Stabilization:** add the Stabilization effect, click **Analyze** in the Inspector (background job with
  progress and cancel; own phase-correlation motion analysis, translation + rotation), then tune Smoothness,
  Auto Zoom (hides borders), Extra Zoom and rotation correction live. The status line says whether the
  analysis is current for the clip. Frames outside the analysed range are not corrected.
- **Title animations:** in/out presets None, Fade, Slide Up, Slide Left, Scale and Typewriter with durations
  (Inspector Title section). Typewriter reveals characters in place. FCPXML export writes titles static (with
  a warning).
- **Effect plug-ins:** third-party video effects from `plugins/` next to the executable or in the app data
  folder, through a stable C ABI (`PluginApi.h`, see `docs/plugins.md`); they appear in the Effects browser and
  Inspector like built-ins. Projects using a plug-in that is not installed still open and render without it.
- **Frame accuracy:** exact integer time, frame-accurate decoding and seeking, and sample-accurate audio.
- **Playback:** real-time with audio as the master clock, and Full/Half/Quarter preview resolution.
- **Inspector:** opacity, scale, position and volume, video effects and audio effects (add, enable, reorder,
  remove, keyframe parameters).
- **Audio effects (per clip, preview = export):** 3-band parametric EQ, high-pass and low-pass filters,
  compressor, limiter, adaptive noise reduction, gain and pan. Add them from the Inspector or the Effects
  browser's **Audio** category; parameters are animatable.
- **Audio metering and master bus:** stereo peak/RMS level meter next to the viewer (peak hold, clip
  indicator), and a −1 dBFS master limiter (Sequence Settings) in front of the final clip protection.
- **Projects:** JSON project files with atomic saves, autosave and crash recovery, and relinking when a
  folder is moved.
- **Export:** H.264/HEVC through platform encoders (VideoToolbox, NVENC, Media Foundation),
  ProRes 422/HQ and MPEG-4, with progress, time remaining and cancel. Exports always read the original
  media (never proxies).
- **Proxy media:** File > Create Proxy Media (or the browser's context menu) writes half-resolution copies in
  the background (ProRes 422 Proxy on macOS; H.264 through the platform encoder elsewhere; MPEG-4 fallback)
  to `<project>.vela-proxies` next to the project (the app cache for unsaved projects), with progress and
  cancel in the status bar. Proxies keep the exact frame rate, frame count and timestamps, so edits are
  frame-identical. View > Preview Media (or the viewer's Original/Proxy combo) switches the preview; missing
  proxies fall back to the originals; audio always plays from the originals. Remove Proxy Media deletes them.
- **Render queue:** "Add to Queue" in the Export dialog renders in the background while you keep editing; each
  job renders the timeline as it was when queued. View > Render Queue (Ctrl+9) lists jobs with status,
  progress and time remaining (cancel, remove, reveal output); a compact indicator sits in the status bar, and
  quitting with unfinished jobs asks whether to cancel them or wait.
- **Preferences:** Edit > Customize Shortcuts (Ctrl+Alt+K): every menu command with search, key editor,
  conflict detection (refuse or swap), reset, and JSON preset import/export; saved per user.
  View > Workspaces: Default, Color (scopes, Effects tab), Audio (meters, wide Inspector, tall timeline) and
  your own saved layouts (panel visibility and sizes). View > Browser / Inspector (Ctrl+4) / Audio Meters.
- **User presets:** "Save Preset…" in the Export dialog (listed after the built-in presets) and in the Effects
  browser (the selected clip's video and audio effect chain; apply it to other clips from the **Presets**
  category, keyframes follow each clip's first frame).

## AI features (on-device)
The **AI** menu and the **AI** tab next to the Effects browser. Everything runs on this computer, media never
leaves it, and every result is an ordinary edit you can inspect and undo (one undo step per command).
The editor works fully without any of it.
- **Remove Silence:** finds stretches below −40 dBFS for at least 0.6 s (adjustable), keeps 0.1 s at each
  side, shows "N ranges, X s" and ripple-deletes them.
- **Split Clip at Scene Changes:** blades the selected clip at detected cuts.
- **Measure / Normalize Loudness:** EBU R128 integrated loudness (libebur128); normalizes to −14, −16 or
  −23 LUFS with the sample peak kept at or below −1 dBFS.
- **Create Short:** picks the liveliest parts (speech, motion, scene changes) into a new 1080×1920 sequence
  with automatic horizontal reframing (position keyframes). Switch sequences in View > Sequences.
- **Translated captions:** tick "Translate to English" (or AI > Add English Captions) to caption speech in any
  language as English text (whisper's translate task; better with the base/small models). Captions are tagged
  with their language and each language exports to its own SRT file.
- **Captions from speech** and **Remove Filler Words** (whisper.cpp): need a speech model. Models (tiny 75 MB,
  base 142 MB, small 466 MB; MIT) are downloaded only when you click Download, verified by SHA-256, loaded only
  while a job runs and freed afterwards. Filler words are listed with checkboxes before anything is cut.
- **Command line:** type Korean or English, e.g. "무음 제거", "자막 만들어줘", "음량 맞춰줘 -16", "쇼츠 30초",
  "1.5배속", "fade in 1s". Parsed locally by rules (no network, no language model).
- CLI: `vela-cli silence|scenes|loudness|transcribe …` (see `vela-cli` without arguments).

Verified by automated tests (TEST_PLAN.md §1) on Windows; real transcription verified with the tiny model and
jfk.wav (CPU). Not yet verified: the Metal backend on a real Mac, accuracy on long or Korean speech, and
speed with the base/small models. On x64 the vcpkg build of ggml has no AVX, so recognition is slower than
native whisper.cpp builds.

## Keyboard
| Key | Action | Key | Action |
|---|---|---|---|
| Space / L / K | Play-pause / play / stop | ← → (Shift ×10) | Frame step |
| ↑ ↓ | Previous / next edit | Home / End | Start / end |
| E W Q D | Append / insert / connect / overwrite | Ctrl+B, Ctrl+Shift+B | Blade / blade all |
| A T B | Select / Trim / Blade tool | Delete, Shift+Del | Ripple delete / replace with gap |
| Alt+[ Alt+] | Trim start/end to playhead | , . (Shift) | Nudge connected clip 1 (10) frames |
| M | Marker | N | Snapping |
| Ctrl+= Ctrl+- Shift+Z | Zoom in/out/fit | Ctrl+Z, Ctrl+Shift+Z | Undo / redo |
| Ctrl+I, Ctrl+E | Import / export | Ctrl+S | Save |
| Alt+G | New compound clip | Ctrl+Shift+G | Break apart clip items |
| Ctrl+[ | Back to parent timeline | Ctrl+G | Create storyline |
| Ctrl+Alt+K | Customize shortcuts | Ctrl+9 | Render queue |
| Ctrl+4 | Show/hide Inspector | Ctrl+7 | Video scopes |
| 1–9 | Cut and switch to multicam angle | Alt+1–9 | Switch angle (no cut) |
| Ctrl+Shift+7 | Angle Viewer | Shift+B | Blade speed (speed ramp) |
On macOS, Ctrl maps to ⌘.

## Build
See `BUILD.md`. On Windows, run `./scripts/dev.ps1 test`. On macOS, CI produces `Chan.app` and a `.dmg`.

## Documentation map
`CLAUDE.md` (agent rules), `PRD.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `TASKS.md`, `PROGRESS.md`,
`HARNESS.md`, `TEST_PLAN.md`, `RESEARCH.md` (+ `docs/research/`), `BUGS.md`, `PERFORMANCE.md`,
`LICENSES.md`, `BUILD.md`, `CHANGELOG.md`, `docs/plugins.md` (video effect plug-in ABI).

## License
Proprietary (not yet decided by the owner). Third-party licenses: `LICENSES.md`.
