# CHANGELOG

## [Unreleased]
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
