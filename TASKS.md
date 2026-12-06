# TASKS.md

Status: Pending · In Progress · Testing · Blocked · Completed (see HARNESS.md §2).
"Evidence" must name tests, CI runs or measurements. No evidence means not Completed.

## Phase 0 — Validation and foundation

| ID | Task | Depends | Acceptance criteria | Status | Evidence / remaining |
|---|---|---|---|---|---|
| T0-1 | Windows toolchain | — | MSVC, CMake, Ninja, Qt 6.10.3, vcpkg installed; FFmpeg LGPL builds | Testing | Toolchain installed locally. FFmpeg LGPL builds on CI Windows + macOS (CI run 47683234307 (a52f481), binary reports "LGPL version 2.1 or later"). Local FFmpeg build interrupted by low memory (PROGRESS.md) |
| T0-2 | Core time + model + magnetic engine | — | Spec tests T1–T4, T6–T17, T20, T22–T24, T29 pass; exact time tests pass | Completed | All core tests pass via CTest on Windows x64 (MSVC) and macOS arm64 (clang), CI run 47683234307 (a52f481); also locally via direct cl build |
| T0-3 | Project I/O | T0-2 | Lossless round trip, atomic save, non-ASCII paths, relative relink, offline detection | Completed | Tests pass on Windows x64 and macOS arm64 CI (CI run 47683234307 (a52f481)): 53/53 total |
| T0-4 | Probe + frame-accurate video decode | T0-1 | Sequential + random seek frame codes exact (30 and 29.97) | Completed | Tests pass on Windows x64 and macOS arm64 CI (CI run 47683234307 (a52f481)): 53/53 total |
| T0-5 | Sample-accurate audio decode + mixer | T0-1 | Sync burst at the exact sample after a seek | Completed | Tests pass on Windows x64 and macOS arm64 CI (CI run 47683234307 (a52f481)): 53/53 total |
| T0-6 | Renderer (preview == export path) | T0-4 | Edited timeline renders the expected source frames | Completed | Tests pass on Windows x64 and macOS arm64 CI (CI run 47683234307 (a52f481)): 53/53 total |
| T0-7 | Export + output verification | T0-6 | Export → reload → frame count/codes/size/fps/A-V sync exact; cancel deletes the file; H.264 via platform encoder | Completed | 53/53 tests on both CI platforms (CI run 47683234307 (a52f481)). H.264 verified via h264_videotoolbox (macOS) and h264_mf (Windows runner). Not yet verified: NVENC on the local GTX 1660, HEVC/ProRes outputs (T1-EXPORT) |
| T0-8 | vela-cli | T0-7 | probe/gen-test/new-project/export/verify work end to end | Completed | CI step 'CLI checks' / 'Deploy and smoke test' on both platforms: export verified 0 unreadable frames (CI run 47683234307 (a52f481)) |
| T0-9 | GUI: browser, viewer, playback, timeline, inspector, export, autosave | T0-6 | Builds; smoke test passes; manual scenario TEST_PLAN §4 steps 1–10 pass on Windows | Testing | Builds on both platforms; offscreen smoke test passes on Windows and on the packaged macOS .app (CI run 47683234307 (a52f481)). **Pending: manual GUI scenario on a real Windows desktop** (needs the local build) |
| T0-10 | CI Windows + macOS arm64 + packaging | T0-1 | Both jobs green incl. .app/.dmg and packaged-app smoke | Completed | CI run 47683234307 (a52f481) green: artifacts vela-windows-x64 (97 MB), vela-macos-arm64 .dmg (55 MB, ad-hoc signed, not notarized) |
| T0-11 | Harness docs | — | All 15 documents exist and are consistent | Completed | Files in repo root |
| T0-12 | Research: FCP behavior, OSS/licensing, REA | — | Reports with sources; decision records | Completed | `docs/research/*`, RESEARCH.md (REA not installed: reasons §4) |

## Phase 1 — Core editor (planned; detailed criteria are written when each task starts)
| ID | Task | Status |
|---|---|---|
| T1-HWDEC | Hardware decode (D3D11VA / VideoToolbox) + fallback + frame cache budget | Pending |
| T1-JKL | Skimming, reverse/shuttle JKL, playback speed, full-screen viewer | Pending |
| T1-RANGE | Range selection, source viewer In/Out, 3-point edits, replace edits | Pending |
| T1-THUMBS | Timeline filmstrip thumbnails + audio waveforms (cached, async) | Pending |
| T1-AUDIO | Expanded audio / split edits / detach audio / audio lanes | Pending |
| T1-STORY | Connected storylines, lift/overwrite to primary, multi-clip drag | Pending |
| T1-RELINK | Relink dialog, project backups, recovery hardening | Pending |
| T1-ROT | Apply display rotation (phone video) in decode/render | Pending |
| T1-EXPORT | Verify every codec per platform; presets; MOV/MP4 options | Pending |
| T1-TESTDATA | VFR, 44.1k, multi-track, long, 4K HEVC, corrupted, stills, rotation test media | Pending |
| T1-PERF | Baseline measurements (PERFORMANCE.md) | Pending |

Phases 2–4: see ROADMAP.md. Tasks get added here when a phase starts.
