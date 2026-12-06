# PROGRESS.md — Session log and recovery point

## Current state (update at the end of every session)
- **Phase:** 0 (technology validation)
- **Current task:** T0-1 (FFmpeg vcpkg build) → first full CMake build → T0-2…T0-9 verification
- **Last good build:** none via CMake yet. Pre-check (direct `cl` build of core + timeline tests): 32 test cases passed.
- **Open failures:** none known. B-001 (non-ASCII path) has a workaround.
- **Next command:** `./scripts/dev.ps1 test` (from `E:\파이널 컷` or `E:\dev\vela-src`)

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
