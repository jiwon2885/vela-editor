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

## Phase 1 — Core editor
"CI" means GitHub Actions on Windows x64 and macOS arm64. "Local" means the Windows dev PC (GTX 1660).

| ID | Task | Status | Evidence / remaining |
|---|---|---|---|
| T1-HWDEC | Hardware decode (D3D11VA / VideoToolbox) + software fallback | Testing | Implemented in VideoDecoder (shared device, get_format fallback, VELA_HWDEC=0). All decode tests pass with it enabled (CI 659715e, local). Remaining: confirm the HW path is actually active on a real GPU (log `usingHardware()`); frame cache budget |
| T1-JKL | Skimming, J/K/L shuttle (reverse, 2x-32x), edit at skimmer | Testing | Implemented (Playback, TimelineWidget); GUI playback test passes. Remaining: off-1x audio is silent (pitch-corrected scrub audio later); full-screen viewer |
| T1-RANGE | Range selection (I/O, Range tool), source In/Out, 3-point edits, range delete | Completed | GUI test "source In/Out drives a 3-point edit" (local + CI 659715e); marked ranges persist (test_projectio) |
| T1-THUMBS | Timeline filmstrips + audio waveforms (async, memory-bounded) | Testing | MediaCache (48 MB LRU, 2 threads). Fixed a Windows loader-lock deadlock (thread_local decoders). Remaining: visual check on a real display |
| T1-AUDIO | Detach audio / split edits | Completed | Timeline::detachAudio + core test + GUI test (save/reopen with detached audio) |
| T1-STORY | Connected storylines (create/break apart), lift, overwrite to primary | Completed | Spec tests T21, T27, T28 + Blade All in storylines (B-017) pass on CI |
| T1-RELINK | Relink offline/moved media | Testing | Document::relinkAsset with compatibility checks; browser context menu. Remaining: GUI test |
| T1-ROT | Display rotation (phone video) | Completed | test "display rotation metadata is applied" (90/180/270) on CI |
| T1-EXPORT | Every codec per platform; presets | Completed | test "every available codec exports frame-exact output" (H.264/HEVC/ProRes/MPEG-4 where available). Local: h264_nvenc 1080p 60 fps; macOS CI: VideoToolbox. Presets in the dialog |
| T1-TESTDATA | VFR, 44.1k, multi-track, long, 4K HEVC, corrupted, stills | Pending | Corrupted/missing covered; others remain |
| T1-PERF | Baseline measurements | In Progress | Idle RSS 81 MB, local NVENC export 60 fps (PERFORMANCE.md) |

## Phase 2 — Professional features
| ID | Task | Status | Evidence / remaining |
|---|---|---|---|
| T2-MODEL | Keyframes, effects, transitions, retime, titles, fades in model + format v2 | Completed | core tests (retiming, transitions, keyframes, titles) on CI 872fdd9+ |
| T2-RENDER | Renderer: effect chains, keyframed transform + rotation, dissolve/dip/wipe, retime, titles; mixer: fades, keyframed volume, crossfades, retimed audio | Completed | media tests (speed/reverse/freeze frame codes, dissolve mix, opacity keyframes, 180 rotation, title pixels, fade-in) local + CI |
| T2-FX | Effects library: color, wheels, LUT (.cube), blur, sharpen, chroma key, crop, flip, vignette, B&W; scopes | Completed | test_effects.cpp (24 cases) |
| T2-UI | Inspector (keyframes, effects, titles, speed, transitions), effects browser, scopes panel | In Progress | UI agent working |
| T2-FCPXML | FCPXML 1.10 export / 1.8-1.15 import | Testing | test_fcpxml (spec example, round trip) local precheck. **FCP compatibility unverified** (needs real FCP). Remaining: app menu, CI run |
| T2-SRT | SRT import/export, captions as title clips | Testing | test_srt local precheck. Remaining: app menu |
| T2-COMPOUND | Compound clips (multicam split out below); blend modes; shape masks | Testing | Local Windows build (MSVC /W4, no new warnings) and 186/186 ctest (3 opt-in skips): core `compound:` cases in test_timeline (creation, break apart incl. trimmed window, trim/slip limits, connected compounds, recursion guard, shared definitions, Reference New Parent Clip, length sync, undo, pruning), test_projectio (format 3 round trip, cycle rejected), test_fcpxml (ref-clip round trip, tcStart import), test_media (compound frames pixel-identical to contents, nested/trimmed/two instances, mask on compound, multiply blend, compound audio = contents within 1e-6, two instances), test_effects (`[blend]`, `[mask]`), test_gui (Alt+G, double-click open/back, edit inside with undo propagates to two instances, break apart, blend combo, mask). `dev.ps1 smoke` passes. Remaining: CI run (Windows + macOS), manual L5 check on a real display, FCP import of exported ref-clips unverified (no FCP) |
| T2-MULTICAM | Multicam clips | Pending | FCPXML `mc-clip` still imported as gaps with a warning |
| T2-PROXY | Proxy media, background render, render queue | Testing | Local Windows build (MSVC /W4, no new warnings), ctest 197/197 (3 opt-in skips), `dev.ps1 smoke` passes. Media: `proxy media keeps frame rate, duration and every frame code (30 and 29.97 fps)`, `every proxy codec of the plan writes frame-exact proxies`, `proxy preview renders the same frames; missing proxies fall back; export uses originals`, `proxy creation can be cancelled and leaves nothing behind`; core: `proxy paths are saved and follow a moved project folder`; GUI: `Create Proxy Media runs in the background; …`, `two exports in the Render Queue render their snapshots while editing continues`. Local proxy encoder: H.264 (NVENC/MF), verified 320×180, 60 frames, 2.000 s with ffprobe. Remaining: CI (Windows + macOS; ProRes Proxy path is macOS-only and unverified locally), manual L5 steps 11–12 on a real display, playback-smoothness measurement with large sources (PERFORMANCE.md) |
| T2-AUDIOFX | EQ, noise reduction, meters, limiter | Pending | |
| T2-PREFS | Shortcut editor, workspaces, presets | Testing | Local: ctest 197/197; GUI tests `shortcut remap persists; conflicts are refused or swapped; presets export and import`, `workspaces switch panels and restore saved layouts`, `effect preset saved from one clip and applied to another; user export presets`; existing `no two actions share a shortcut` passes; core `effect chains round trip through the preset JSON`. Remaining: CI, manual L5 step 13 (dialog usability on a real display, macOS ⌘ key display), tooltips that name shortcuts are static and do not follow remapping |

## Phase 3 — AI (planned)
Captions (whisper.cpp), silence detection/removal, scene detection, loudness normalization (libebur128),
highlights/shorts with reframe, filler-word removal, natural-language commands. On-device only.