# PROGRESS.md — Session log and recovery point

## Current state (update at the end of every session)
- **Status:** Development Complete + macOS Build Complete (FINAL_REPORT.md). Phases 0–3 implemented and
  tested; performance phase, post-optimization re-verification and packaging done. Not Runtime Verified
  (no real Mac). Signing/notarization not applicable (personal use).
- **Last good build:** commit 0bfd4f5, CI run 47761217133, green on Windows x64 and macOS arm64: 245 tests
  (241 pass + 4 opt-in skips), GUI E2E, CLI export verification, packaged .app/.dmg + packaged-app smoke,
  real whisper transcription + translation (Windows gated step; macOS CLI transcript).
- **Install:** v0.1.0 GitHub Release (Vela-arm64.dmg); one-command install `scripts/install-macos.sh`, verified on CI
  (run 47767934135: downloads the latest release, installs without quarantine, packaged smoke passes).
- **Final verification loop:** local Windows full suite 245/245 three consecutive times on 0bfd4f5.
- **Open bugs:** none (B-001…B-030 fixed). See BUGS.md.
- **Deferred:** T3-BGREMOVE (background removal; needs an ML runtime + segmentation model).
- **Next steps (user side):** real-Mac checklist (FINAL_REPORT.md §7 / BUILD.md §5). Optional follow-ups:
  background removal, smooth speed-ramp transitions, Angle Editor, GPU compositing. (Pitch-corrected retime
  audio and audible shuttle: T2-PITCH, Testing.)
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
### 2026-12-07 — T2-MOTION (interface motion), not committed yet
- `src/app/Motion.*` (+ `Motion_mac.mm`, Reduce Motion), timeline glides/fades/smooth zoom and scroll, trackpad
  pinch, partial playhead repaints, View > Interface Animations. Local: ctest 256/256 three times (4 opt-in
  skips), smoke passes, bench A/B in PERFORMANCE.md. Next: review, commit, CI (first macOS compile of the .mm),
  real-Mac checks (pinch/momentum, 120 Hz, Reduce Motion).
### 2026-12-07 — T2-PITCH (pitch-preserving retime, audible shuttle), not committed yet
- Own WSOLA stretcher `src/media/TimeStretch.*` (no new library), `TransportAudio.*` for J/K/L audio,
  `Clip::preservePitch` (default on; format 5 only when off), mixer stretch path, Inspector checkbox +
  Clip > Retime > Preserve Pitch, playback clock = start + rate × heard output. Local: ctest 273/273 twice
  (4 opt-in skips), `dev.ps1 smoke` passes, bench numbers in PERFORMANCE.md, jfk.wav inspection in TASKS.md.
  Next: review, commit, CI (macOS build + no-audio-device clock path), listening on real material and a real Mac.