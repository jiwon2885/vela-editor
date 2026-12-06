# TASKS.md

Status: Pending · In Progress · Testing · Blocked · Completed (see HARNESS.md §2).
"Evidence" must name tests, CI runs or measurements. No evidence means not Completed.

## Phase 0 — Validation and foundation

| ID | Task | Depends | Acceptance criteria | Status | Evidence / remaining |
|---|---|---|---|---|---|
| T0-1 | Windows toolchain | — | MSVC, CMake, Ninja, Qt 6.10.3, vcpkg installed; FFmpeg LGPL builds | In Progress | MSVC 17.14, CMake 4.4.3, Ninja, Qt 6.10.3, vcpkg installed. FFmpeg build failed once (B-001), retry running |
| T0-2 | Core time + model + magnetic engine | — | Spec tests T1–T4, T6–T17, T20, T22–T24, T29 pass; exact time tests pass | Testing | Pre-check build (cl /W4, no warnings): **32 test cases / 1,497 assertions passed**. Pending: the same via CMake/CTest and on macOS CI |
| T0-3 | Project I/O | T0-2 | Lossless round trip, atomic save, non-ASCII paths, relative relink, offline detection | Testing | `test_projectio.cpp` written; not yet run |
| T0-4 | Probe + frame-accurate video decode | T0-1 | Sequential + random seek frame codes exact (30 and 29.97) | Testing | `test_media.cpp` written; not yet run |
| T0-5 | Sample-accurate audio decode + mixer | T0-1 | Sync burst at the exact sample after a seek | Testing | not yet run |
| T0-6 | Renderer (preview == export path) | T0-4 | Edited timeline renders the expected source frames | Testing | not yet run |
| T0-7 | Export + output verification | T0-6 | Export → reload → frame count/codes/size/fps/A-V sync exact; cancel deletes the file; H.264 via platform encoder | Testing | not yet run |
| T0-8 | vela-cli | T0-7 | probe/gen-test/new-project/export/verify work end to end | Testing | not yet run |
| T0-9 | GUI: browser, viewer, playback, timeline, inspector, export, autosave | T0-6 | Builds; smoke test passes; manual scenario TEST_PLAN §4 steps 1–9 pass on Windows | Testing | Code written; not yet compiled |
| T0-10 | CI Windows + macOS arm64 + packaging | T0-1 | Both jobs green incl. .app/.dmg and packaged-app smoke | Pending | Workflow written; repo not yet pushed |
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
