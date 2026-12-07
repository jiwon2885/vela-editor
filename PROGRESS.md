# PROGRESS.md — Session log and recovery point

## Current state (update at the end of every session)
- **Phase:** 0 + 1 + 2 core + 3 (AI) implemented. Remaining: Phase 2 audio effects/meters (agent working),
  UI polish (icons), proxies, render queue, multicam, shortcut editor; then performance phase
  (§19), re-verification (§20), release packaging (§21).
- **Last good build:** commit f047873, CI run 47704888594, green on Windows x64 and macOS arm64: 144 tests
  (141 pass + 3 opt-in skips), GUI E2E, CLI E2E, packaged .app/.dmg. Real whisper transcription in CI
  (Windows gated step; macOS CLI printed the correct JFK transcript).
- **Local Windows:** full build OK; 144 tests pass; NVENC export 60 fps at 1080p; GUI runs on the real desktop
  (window screenshot reviewed 2026-12-07).
- **Open bugs:** none of the reviewed ones (B-029 fixed 2026-12-07). See BUGS.md.
- **Multicam, speed ramps, translated captions (T2-MULTICAM, T2-RAMPS, T3-TRANSLATE) and B-029:** implemented,
  Testing (local Windows: MSVC /W4 clean, ctest 245/245 incl. 4 opt-in skips; the env-gated whisper translate
  test passed locally with ggml-tiny.bin + jfk.wav; `dev.ps1 smoke` OK). CI pending, not committed yet.
- **Curves, stabilization, title animation, plug-ins (T2-CURVES, T2-STAB, T2-TEXTANIM, T2-PLUGINS):**
  implemented, Testing (local Windows: MSVC /W4 clean, ctest 219/219 incl. 3 opt-in skips, smoke OK; CI
  pending, not committed yet). Plug-in ABI documented in docs/plugins.md.
- **Proxies, render queue, preferences (T2-PROXY, T2-PREFS):** implemented, Testing (local 197/197 incl. 3
  opt-in skips, smoke OK; CI pending, not committed yet).
- **Next steps:** integrate the audio agent's work → icon/UI polish (src/app/Icons.cpp is ready, not yet in CMake)
  → proxies / render queue → performance profiling and GPU compositing. Compound clips, blend modes and
  shape masks are implemented (T2-COMPOUND, Testing: local 186/186, CI pending).
- **Commands:** `./scripts/dev.ps1 build`; tests: set PATH to Qt bin + CMake bin, `QT_QPA_PLATFORM=offscreen`,
  `ctest --test-dir E:\dev\vela-build\windows-release -j 3`.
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