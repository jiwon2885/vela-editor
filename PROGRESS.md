# PROGRESS.md — Session log and recovery point

## Current state (update at the end of every session)
- **Phase:** 0 (technology validation). All Phase 0 tasks are done except T0-1 (local FFmpeg build) and
  T0-9 (manual GUI scenario).
- **Last good build:** CI run 47683234307, commit a52f481. Windows x64 and macOS arm64 are both green:
  53/53 tests each, CLI end-to-end, GUI smoke, and the packaged .app/.dmg (ad-hoc signed).
- **Local Windows build:** the FFmpeg vcpkg build was stopped by Claude Code during compilation because the PC
  was critically low on memory (16 GB RAM, other heavy apps running). It has not been restarted and needs the user's OK.
  The core pre-check (direct cl build) passes: 34 test cases / 1,512 assertions.
- **Open failures:** none in CI. BUGS.md open items: B-017 (Blade All inside connected storylines), B-018 (MPEG-4 at 119.88 fps).
- **Next steps:**
  1. With enough free RAM, run ./scripts/dev.ps1 test, then ./scripts/dev.ps1 run, and execute TEST_PLAN §4 manually (T0-9).
     Verify NVENC on the GTX 1660 (`vela-cli encoders`).
  2. Phase 1: T1-PERF baseline, T1-HWDEC, T1-THUMBS, T1-JKL, T1-RANGE (see TASKS.md).
## Environment facts (verified 2026-12-07)
- Windows 11 Pro 26300, i5-9400F, GTX 1660, 16 GB RAM. Disks: C 56 GB free, E 92 GB free.
- Tools: git 2.53, gh 2.95 (account `jiwon2885`, scopes repo+workflow), Python 3.11, Node 24,
  MSVC 17.14 Build Tools, CMake 4.4.3, Ninja, Qt 6.10.3 at `E:\dev\Qt`, vcpkg at `E:\dev\vcpkg` (commit 0e54c56a).
- FFmpeg CLI 8.1 (GPL "full" build from winget) is available for **manual inspection only**. It is not linked
  or shipped.
- Junction `E:\dev\vela-src` → `E:\파이널 컷`; build root `E:\dev\vela-build` (B-001).
- Claude Code capabilities used: subagents (research), background shell tasks. MCP/skills/worktrees
  are available but not needed yet.

## User decisions (2026-12-07)
- Install the toolchain: approved.
- FFmpeg/codecs: **LGPL only** (closed-source distribution kept possible).
- GitHub: **public repository** (free macOS CI).
- REA: install only if research checks out. Result: not installed (RESEARCH.md §4); revisit on demand.

## Session log
### 2026-12-07 — Session 1
- Surveyed the environment. Installed the toolchain. Ran research (FCP behavior spec, OSS/licensing, REA).
- Implemented core (time, model, magnetic timeline, undo, project I/O), media (decode, render, mix,
  export, test media), CLI, Qt GUI, CI workflow, packaging script, all harness docs.
- FFmpeg vcpkg build: first attempt failed (B-001), retried with an ASCII install root.
- CI iterations: B-006 (clang deque), frame-rate probe snapping bug (30 snapped to 29.97; fixed in d182239),
  package script exec bit. Run 47683234307 is the first fully green run on both platforms.
- An independent review agent found 12 issues. 10 were fixed (B-007…B-016) and 2 are open (B-017, B-018).