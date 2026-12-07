# PROGRESS.md — Session log and recovery point

## Current state (update at the end of every session)
- **Status:** Development Complete + macOS Build Complete (FINAL_REPORT.md). Phases 0–3 implemented and
  tested; performance phase, post-optimization re-verification and packaging done. Not Runtime Verified
  (no real Mac). Signing/notarization not applicable (personal use).
- **Release v0.1.3 (latest, 2026-12-08):** tag v0.1.3 from 7f7add5, CI run 47916272404 green on Windows x64 and
  macOS arm64; assets Chan-arm64.dmg (installer) + Chan-0.1.3-arm64-unsigned.dmg. Contents: View > Language (ko/en/ja),
  HDR tone mapping, lag-free playback after import, FCP-style layout and clips, colour bar, faster export, FCP editing
  tools (T2-FCPTOOLS). Local: ctest 302/302 three runs, smoke passes, soak no growth.
  Next: real-Mac check (HDR iPhone footage colour, 4K60 playback/export speed, Korean UI, new tools).
- **Release v0.1.2:** app renamed to **Chan** with a photo icon (user-approved, public repo);
  CI run 47805962006 green on both platforms; installer downloads Chan-arm64.dmg and removes an old Vela.app.
- **Last good build:** commit c48d25b, CI run 47798907615, green on Windows x64 and macOS arm64 (286 tests
  incl. 4 opt-in skips). Release **v0.1.1** published from that run's .dmg (install-macos.sh downloads it).
  v0.1.1 adds interface motion, audible shuttle + Preserve Pitch, fixes B-031..B-038, optimization pass.
- **Final verification loop:** local Windows full suite 245/245 three consecutive times on 0bfd4f5.
- **Open bugs:** none (B-001…B-038 fixed; B-031…B-038 in the 0.1.1 pass, not committed yet). See BUGS.md.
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
### 2026-12-07 — Release 0.1.1 pass (review-3 fixes + measured optimization), not committed yet
- Fixed B-031…B-038 (FCPXML multicam angle length/clamp, Angle Viewer freeze + decoder release, live cut at the
  presented frame, timecode re-probe, relink of unused multicams, sync cancel, midnight wrap) and the
  `install-macos.sh` ~/Applications warning. 13 new tests (see TASKS.md R-0.1.1).
- Optimizations (PERFORMANCE.md "Release 0.1.1 pass", interleaved A/B vs e0e0df4 + tooling): pitch-preserved clips
  reuse audio decoders (retimed project mix 13x → 72x realtime, 8x shuttle 1.8x → 20x), renderer seeks idle
  decoders (multicam memory −110 MB / −770 MB with 4K Angle Viewer), shuttle frame cap (8x CPU 250 → 177 %),
  Angle Viewer hardware decoding (4 × 1080p: 191 → 103 % CPU; 4 × 4K: 0 → 9.7 sets/s). Render checksums and FFV1
  exports identical.
- Local: ctest 286/286 three consecutive runs (4 opt-in skips), `dev.ps1 smoke` passes. Unpushed local commits
  702bf2f and e0e0df4 are still ahead of origin.
- Next: review the diff, commit, push, CI (Windows + macOS), then tag v0.1.1. Command:
  `git -C "E:\파이널 컷" status` then commit; real-Mac checks for the Angle Viewer (VideoToolbox) and the install warning.
### 2026-12-07 — 0.1.3: languages, HDR colour, playback lag, layout (user requests)
- Language: Qt .ts translations (4 translation subagents, terms harmonised), `scripts/i18n.py`, `Language.*`.
- Colour: user reported a "hazy" look → measured: SDR path accurate (±3 codes vs FFmpeg), HDR/HLG shown untone-mapped
  (saturation 93 vs 210) → `HdrTone.*`. Note: FFmpeg's zscale HLG is not BT.2100-exact (per-channel OOTF), so tests
  use spec-built HLG/PQ pictures from an SDR source instead.
- Lag: user reported lag that clears after a long wait → background thumbnail decoding of 4K GOPs; fixed (B-041).
  Also found the 60p clock jump (B-042) with `--bench-playback` (clockStepMaxMs, queueEmptyTicks).
- Layout: `--screenshot` before/after; proportions, panel headers, compact theme.
- Local: ctest 291/291 (one full run after the last change), smoke passes.
- Colour bar (user request with an iMovie screenshot): `ColorBar.*`, GUI test, ko/ja strings (1024 total).
- Export speed (user asked): measured 8 s of 4K60 HLG → H.264 in 27 s on this PC (SDR 4K60: 1.5x real time).
  Tried fusing Y'CbCr→RGB into the tone mapper and a 65³ 3D LUT: both slower under MSVC RelWithDebInfo
  (34–38 s; MSVC does not vectorise the loops, reason 1200), reverted. The Mac build is Release/clang.
  Open: measure HDR export on a real Mac; if slow, NEON/Accelerate or GPU tone mapping.
### 2026-12-08 — clock fix after macOS CI, parallel export
- macOS CI failed twice on "fast shuttle ... dropped8 < 30" (30, 33): the soft clock kept running ~90 % speed while
  audio stalled (picture ahead of sound). Now it slows to a stop within ~30 ms when ahead, speeds up ≤ 25 % when
  behind and re-syncs at once beyond 60 ms. Local: shuttle drops 0–3; quiet-machine playback HDR 4K60 55–58 fps.
- Export: 2 render workers + conversion in the workers (T2-EXPORTPAR). Note: benchmark only on a quiet machine
  (other processes pushed CPU load to 67–91 % and doubled export times during this session).
- Local: ctest 292/292, smoke passes.
### 2026-12-08 — export speed, FCP audit, verification
- Export: zero-copy lone clips + SSE2/NEON tone mapping (HLG 4K60 8 s: 26.3 → 14.7 s; SDR 5.9 → 5.0 s; bit-identical).
- Audit subagent (14 gaps vs FCP/Premiere) → T2-FCPTOOLS implemented with tests.
- CI: macOS shuttle test failed repeatedly ("dropped8 < 30"): drops came from presentation skips on the VM's slow
  main thread; shuttle frame rate now reacts to late renders and presentation skips. GitHub Actions had a major
  outage and macOS runner capacity problems (jobs cancelled without a runner); `scratchpad/ci_watch.sh` retries.
- Soak (3 min, local, with exports): no growth (saw-tooth around exports; the reported slope is sampling noise).
