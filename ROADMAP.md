# ROADMAP.md

Each phase ends with its exit criteria verified (HARNESS.md), Windows and macOS CI green, and the docs
updated. Dates are not fixed. Order follows technical dependencies.

## Phase 0 — Technology validation and foundation
Exit: one connected flow works on Windows and builds and tests on macOS arm64 CI:
import → info → play → frame step → trim/blade → save/reopen → export → verify output.
- Toolchain (MSVC, CMake, Ninja, Qt 6.10, vcpkg FFmpeg 9.1 LGPL)
- Core: exact time, model, magnetic edit engine with spec tests T1–T29, undo, project I/O
- Media: probe, frame-accurate video decode, sample-accurate audio decode, renderer, mixer, export
- CLI for headless verification; frame-coded test media generator
- Minimal real GUI: browser, viewer + transport, timeline (tools, trims, drag/drop), inspector, export
- CI: Windows + macOS build/test/package (.app, .dmg)
- Harness docs

## Phase 1 — Core editor (ship-quality basics)
1. Hardware decode (D3D11VA / VideoToolbox) with software fallback; frame cache with memory budget
2. Skimming, full JKL (reverse, speed steps), playback speed, full-screen viewer
3. Range selection, browser In/Out (source viewer), 3-point edits, replace edits
4. Timeline thumbnails (filmstrip) and audio waveforms (cached)
5. Expanded audio and split edits; detach audio; audio lanes
6. Connected storylines (create/break apart), lift/overwrite to primary, multi-select drag
7. Relink dialog; project backups/versions; robust recovery
8. Export: all codecs verified per platform, presets, MOV/MP4 options
9. Accessibility of keyboard workflows; shortcut reference
10. Performance pass 1 (1080p30 real-time; 4K with HW decode)

## Phase 2 — Professional features
GPU compositing via QRhi (Metal / D3D11 / Vulkan) → transitions, transform/crop/blend, keyframes,
speed ramps, color pipeline (wheels, curves, LUT, color management), scopes, titles/subtitles (SRT),
audio effects/EQ/meters/fades, compound clips, multicam, proxies, background rendering, render queue,
FCPXML import/export, user presets, workspaces, shortcut editor, plug-in API.

## Phase 3 — AI (on-device first)
whisper.cpp captions (multi-language) → silence and filler detection/removal → scene detection →
auto-cut/highlights/shorts → reframe 16:9→9:16 with tracking → background removal → loudness
normalization and denoise → natural-language edit commands. Models download lazily and unload when idle.

## Phase 4 — Hardening, optimization, release
Full verification loop (3 consecutive green runs), profiling and optimization (PERFORMANCE.md), and a
post-optimization regression pass. Then a macOS Release build, Developer ID signing and notarization
(needs the user's Apple account), the DMG, and real-Mac verification checklist.
