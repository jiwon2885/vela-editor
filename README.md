# Vela

A cross-platform professional video editor with a magnetic-timeline workflow, built with C++20,
Qt 6 and FFmpeg (LGPL). It is developed on Windows, and its primary release target is macOS on
Apple Silicon.

> Status: **Phase 0 (technology validation)**. See `PROGRESS.md` and `TASKS.md` for what is
> implemented and what is verified.

Vela is an independent project. It is inspired by public descriptions of Final Cut Pro's editing
workflow and contains no Apple code or design assets. "Final Cut Pro" is a trademark of Apple Inc.

## Features (current)
- **Magnetic timeline:** a gap-free primary storyline, gap clips and connected clips that stay attached
  to their parent's media frames.
- **Edits:** Append (E), Insert (W), Connect (Q), Overwrite (D), Blade (Ctrl+B / B tool),
  Delete (ripple), Replace with Gap (Shift+Del), and ripple trim, roll, slip and slide (T tool).
- **Timeline:** snapping (N), zoom, markers (M), and undo/redo for every edit.
- **Frame accuracy:** exact integer time, frame-accurate decoding and seeking, and sample-accurate audio.
- **Playback:** real-time with audio as the master clock, and Full/Half/Quarter preview resolution.
- **Inspector:** opacity, scale, position and volume.
- **Projects:** JSON project files with atomic saves, autosave and crash recovery, and relinking when a
  folder is moved.
- **Export:** H.264/HEVC through platform encoders (VideoToolbox, NVENC, Media Foundation),
  ProRes 422/HQ and MPEG-4, with progress, time remaining and cancel.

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
On macOS, Ctrl maps to ⌘.

## Build
See `BUILD.md`. On Windows, run `./scripts/dev.ps1 test`. On macOS, CI produces `Vela.app` and a `.dmg`.

## Documentation map
`CLAUDE.md` (agent rules), `PRD.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `TASKS.md`, `PROGRESS.md`,
`HARNESS.md`, `TEST_PLAN.md`, `RESEARCH.md` (+ `docs/research/`), `BUGS.md`, `PERFORMANCE.md`,
`LICENSES.md`, `BUILD.md`, `CHANGELOG.md`.

## License
Proprietary (not yet decided by the owner). Third-party licenses: `LICENSES.md`.
