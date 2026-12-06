# CLAUDE.md — Vela

Vela is an independent, cross-platform professional video editor (C++20, Qt 6 Widgets,
FFmpeg LGPL). It is inspired by Final Cut Pro's magnetic-timeline workflow. It contains no
Apple code or design assets. Development happens on Windows; the shipping target is
macOS Apple Silicon.

## Read first in every new session (in order)
1. `PROGRESS.md`: current state, last good build, next command
2. `TASKS.md`: task list, status and acceptance criteria
3. `HARNESS.md`: build/test/verify rules (the "done" definition)
4. `ARCHITECTURE.md`: module boundaries and key decisions

Reference only when needed: `PRD.md`, `RESEARCH.md` (and `docs/research/*`), `TEST_PLAN.md`,
`BUGS.md`, `PERFORMANCE.md`, `LICENSES.md`, `BUILD.md`, `ROADMAP.md`.

## Non-negotiable rules
- **Never claim unverified results.** "Implemented" ≠ "Verified". Use the statuses in TASKS.md.
- **LGPL only.** FFmpeg must not be built with `gpl`/`nonfree`/x264/x265. Qt: LGPL modules only
  (no Charts/Graphs/Quick3D/etc. — see LICENSES.md). Ask the user before any license-affecting change.
- **Core stays UI-free.** `src/core` uses no Qt and no FFmpeg; `src/media` uses no Qt.
- **Time is integer ticks** (705,600,000 per second, `vela/core/Time.h`). Never use floating point
  for edit positions.
- Preview and export share one render path (`FrameRenderer`/`AudioMixer`). Don't fork it.
- Every enabled button/menu item must do something real. Hide or disable unfinished features.
- Don't delete or weaken tests to make them pass. Don't skip hooks. Don't force-push.
- Paid services or paid CI minutes need user approval (the repo is public, so CI is free).

## Commands (Windows, PowerShell)
```
./scripts/dev.ps1 build    # MSVC env + CMake preset + build (ASCII junction E:\dev\vela-src)
./scripts/dev.ps1 test     # build + ctest (core + media integration tests)
./scripts/dev.ps1 smoke    # launch GUI, auto-quit after 3 s
./scripts/dev.ps1 run      # launch the app
```
CLI for headless checks: `E:\dev\vela-build\windows-release\bin\vela-cli.exe` (`probe`, `gen-test`,
`new-project`, `export`, `verify`, `render-frame`, `encoders`).

## Environment gotcha
The repo path `E:\파이널 컷` contains non-ASCII characters, which break FFmpeg's MSYS build.
Always build through `E:\dev\vela-src` (junction) with output in `E:\dev\vela-build`.

## Session end
Update `PROGRESS.md` (state, last good build, failing items, next command) and `TASKS.md`, then commit.
