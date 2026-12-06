# CHANGELOG

## [Unreleased] — Phase 0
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
