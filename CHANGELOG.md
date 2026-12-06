# CHANGELOG

## [Unreleased]
### Added — Phase 2 compound clips and compositing
- Compound clips (FCP semantics): project-level shared definitions (`Project::compounds`), `ClipKind::Compound`
  instances in compound time, trimmable/slippable/connectable with the contents as media limits. New Compound
  Clip (Alt+G) from a contiguous storyline range or from connected clips; Break Apart Clip Items
  (Ctrl+Shift+G) now handles storylines and compound clips (a trimmed compound breaks apart into its visible
  part); Reference New Parent Clip; Open Compound Clip / double-click, Back to Parent Timeline (Ctrl+[) with
  a breadcrumb and Back button in the timeline toolbar. Edits inside have their own undo history and change
  every instance; instances follow their contents' length. Recursion guard (also on load).
- Renderer and mixer render compound clips recursively (contents on a transparent canvas, then the clip's own
  effects, transform and blend; inner audio mixed, then the clip's volume/fades/effects), depth limit 16.
- Blend modes per clip (Normal, Multiply, Screen, Overlay, Add, Darken, Lighten, Difference, Soft Light):
  Inspector "Blend mode" in the Video section; compositing is now straight-alpha correct on transparent
  backdrops (unchanged, bit-identical results over opaque backdrops in Normal mode).
- Shape masks: "Shape Mask (Rectangle)" and "Shape Mask (Ellipse)" video effects (category Masks): centre,
  size, rotation, feather, invert, all animatable.
- Project format 3 (written only when a project has compound clips; version-2 files still load and projects
  without compounds are still written as version 2). Clip settings key `blend` (absent = normal).
- FCPXML: compound definitions are exported as `<media><sequence>` resources used by `<ref-clip>`, and imported
  back (FCP `tcStart` of the compound mapped to compound time); multicam is still imported as gaps with a
  warning. Blend modes are not exchanged (the DTD leaves `adjust-blend mode` values undefined): warning.
### Added — Phase 2 audio
- Per-clip audio effects (`Clip::audioEffects`, project key `audioEffects`; older version-2 files load with
  none): 3-band parametric EQ, high-pass, low-pass, compressor, limiter, spectral-gating noise reduction
  (adaptive noise estimate, latency compensated), gain, pan. Animatable parameters; applied after
  decode/retime and before volume, fades and crossfades in `AudioMixer`, so preview and export match.
  Stateful processing is chunk-size independent; seeks prime the effect state from preceding clip audio.
- Inspector "Audio Effects" section (add menu, enable, reorder, remove, parameter rows with keyframes) and an
  "Add Effect" menu in the video Effects section; Effects browser "Audio" category.
- Master bus limiter at −1 dBFS (Sequence Settings, on by default, undoable) before the final hard clip.
- Stereo level meter next to the viewer (peak + 300 ms RMS, −60..0 dBFS, peak hold, latching clip
  indicator), synchronised with the audio clock; also works without an audio device.
- Through edits require equal audio effects; Detach Audio moves the audio effects to the audio clip.

## Phase 0
### Added
- Exact integer time base (705,600,000 ticks/s) with 128-bit mul/div and timecode/FCPXML rational formatting.
- Magnetic timeline engine: primary storyline, gaps, connected clips pinned to parent media (FCPXML model),
  append/insert/overwrite/connect, blade/blade all/blade clip, ripple delete, replace with gap,
  delete keeping connected clips, range delete, join through edit, ripple trims, roll, slip, slide,
  reorder, connected moves with lane collision avoidance, duplicate, markers, snapshot undo/redo.
- Versioned JSON project format with atomic save, relative media relinking and offline detection.
- FFmpeg (LGPL) media layer: probe, frame-accurate video decode, sample-accurate audio decode,
  CPU compositor (lane order, scale/position/opacity), audio mixer (gain), export with platform encoder
  selection, progress/cancel and deletion of partial files.
- Frame-coded test media generator and readers for automated output verification.
- `vela-cli`: version, probe, encoders, gen-test, new-project, export, verify, render-frame.
- Qt desktop app: media browser (thumbnails, search, sort, drag), viewer with transport and preview
  quality, timeline (select/trim/blade tools, ripple/roll/slip/slide, snapping, zoom, drag and drop,
  markers), inspector (opacity, scale, position, volume, enable), export dialog (only usable encoders,
  ETA, cancel), sequence settings, autosave and crash recovery, keyboard shortcuts.
- CI for Windows x64 and macOS arm64 with tests, smoke tests, .app/.dmg packaging.
- Harness documentation set.
