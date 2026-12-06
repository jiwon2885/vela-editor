# BUGS.md — Defects and environment issues

| ID | Status | Area | Summary | Cause | Fix / workaround | Found |
|---|---|---|---|---|---|---|
| B-001 | Fixed (workaround) | Build / Windows | vcpkg FFmpeg build failed: `LNK1104: cannot open file '...\build\vcpkg_installed\x64-windows\lib.obj'` | The vcpkg install root was inside `E:\파이널 컷`; the non-ASCII path was mangled by MSYS bash into the linker `-libpath`, splitting the argument | vcpkg install root and build dirs moved to `E:\dev\vela-build`; source accessed via ASCII junction `E:\dev\vela-src`. Documented in BUILD.md and CLAUDE.md | 2026-12-07 |
| B-002 | Fixed (pre-commit review) | Core / Timeline | `bladeAll` used `PlacedClip` pointers after erasing elements from the same vector (dangling) | Layout pointers invalidated by `erase` | Collect ids and ranges first, then mutate | 2026-12-07 |
| B-003 | Fixed (pre-commit review) | Core / Timeline | Slip of a connected clip changed its anchor offset (the clip would move in time) | Wrong formula | Slip changes `start` only | 2026-12-07 |
| B-004 | Fixed (pre-commit review) | App / Browser | Thumbnail worker used `QPixmap` off the GUI thread (undefined behavior) | Qt threading rule | Compose on `QImage` in the worker, convert on the main thread | 2026-12-07 |
| B-005 | Fixed (pre-commit review) | App / Playback | Edits during playback restarted audio from the play start | Audio and video shared one generation counter | Separate `audioEpoch_` | 2026-12-07 |
| B-006 | Fixed (CI) | App / Playback | macOS clang: `std::deque` has no `data()` in AudioRing | MSVC was not yet compiling the app | Copy with iterators | 2026-12-07 |
| B-007 | Fixed, pending verification | Playback / Render | Opening another project kept decoders keyed by asset id, so the wrong file could play (ids restart per project) | Decoder pools live for the app's lifetime | `Snapshot::projectEpoch`; workers clear pools when it changes | 2026-12-07 (review) |
| B-008 | Fixed, pending verification | Playback | Audio permanently lagged video by startup latency and underruns | Silence padding counted in the device clock | Clock = real samples consumed − samples still in the device buffer | 2026-12-07 (review) |
| B-009 | Fixed, pending verification | Playback | Slow rendering made video drift behind audio instead of dropping frames | Worker rendered frames strictly in order | Worker skips to the frame at the published clock; drops are counted | 2026-12-07 (review) |
| B-010 | Fixed, pending verification | Media / Decode | MKV (1 ms time base) showed the previous frame on about every 3rd frame | Exact `pts <= t` against rounded timestamps | Tolerance of half a time-base unit (≤ 1/4 frame) | 2026-12-07 (review) |
| B-011 | Fixed, pending verification | Render | Clip scale up to 1600% decoded huge images (could allocate 500 MB+ or crash) | Decoded at output × scale | Decode at most at output size; magnify while compositing (bilinear, output-bounded) | 2026-12-07 (review) |
| B-012 | Fixed, pending verification | Media / Audio | A mid-stream channel/format change could crash the resampler | swr configured once | Reconfigure swr when frame parameters change | 2026-12-07 (review) |
| B-013 | Fixed, pending verification | Export | A failed export could delete an existing destination file or leave a partial file | Deletion ran while the file was open, or deleted a file never written | Export to `*.vela-partial.<ext>`, rename on success, remove temp only | 2026-12-07 (review) |
| B-014 | Fixed, pending verification | Core | Range delete kept connected clips of fully deleted clips (spec §1.5) | — | Only partially deleted clips' children are re-attached | 2026-12-07 (review) |
| B-015 | Fixed, pending verification | Core | Clips from media could be 1 frame longer than the media (rounding up) | `roundToFrame` | `floorToFrame` | 2026-12-07 (review) |
| B-016 | Fixed, pending verification | Project I/O | A wrong `nextId` in a file could cause id collisions | Counter restored from assets only | Scan all ids on load | 2026-12-07 (review) |
| B-017 | Open | Core | Blade All does not cut clips inside connected storylines | Only depth-1 clips are handled | Task T1-STORY | 2026-12-07 (review) |
| B-018 | Open | Export | MPEG-4 export fails at 119.88 fps (time base denominator > 65535) | Encoder limit | Task T1-EXPORT | 2026-12-07 (review) |
| B-019 | Fixed | Core | Transitions were never revalidated after neighbouring edits (trim, delete, speed, slip, duplicate) and rendered past clip bounds or onto frozen frames | Only setTransition checked handles | `sanitizeTransitions` in normalizePrimary + `Timeline::finish()` after every Document edit; shortens to the longest fitting length or removes | 2026-12-07 (review 2) |
| B-020 | Fixed | FCPXML | `<asset start>` (camera timecode origin) was ignored, so imported clips exceeded their media | — | Asset origin mapped through retime anchors; export writes media time and shifts child offsets | 2026-12-07 (review 2) |
| B-021 | Fixed | Audio | Fade-in produced negative (phase-inverted) gain in a transition's pre-roll | Unclamped ratio | Clamped fade ratios | 2026-12-07 (review 2) |
| B-022 | Fixed | Core | Blade copied fades to both halves (dip at the cut); join lost the transition and ignored retime/effects/title | splitClip/joinThroughEdit | Fades stay on outer edges; join compares all fields and keeps the right side's transition | 2026-12-07 (review 2) |
| B-023 | Fixed | Core | Editing a caption's text dropped its "Caption: " name prefix (SRT export lost it); UTF-8 cut mid-character | setTitle renamed blindly | Only derived names follow the text; prefix kept; UTF-8 boundary | 2026-12-07 (review 2) |
| B-024 | Fixed | FCPXML | Markers after a transition were exported half a transition late; imported project name blank | Shifted offsets; use after move | Written-coordinate markers; name taken from stored sequence | 2026-12-07 (review 2) |
| B-025 | Fixed | App | A thumbnail that failed to decode was retried on every repaint (endless CPU use) | No negative cache | `failedThumbs_` | 2026-12-07 (review 2) |
| B-026 | Fixed | Audio | A clip between two transitions lost its incoming crossfade; retimed audio had a phase jump per mix() call | One crossfade slot; integer phase | Separate in/out crossfades; fractional phase | 2026-12-07 (review 2) |
| B-027 | Fixed | Project I/O | Invalid rationals (den 0) loaded and crashed later; unsorted keyframes; NaN written as null made files unloadable | No validation | Reject den ≤ 0, sort keyframes, never write non-finite numbers | 2026-12-07 (review 2) |
| B-028 | Fixed | Playback / SRT | Edits during playback could stop rendering after the old end; SRT "1,5" read as 5 ms; negative fields accepted | — | Reset exhausted flag, direction-aware resume; digit-scaled fractions, range checks | 2026-12-07 (review 2) |
| B-029 | Open | Core | Reverse retime shows media `end` (one frame after the range) on its first frame | Exclusive end used as anchor | Planned: anchor at last frame and treat reverse ranges as (start, end] | 2026-12-07 (review 2) |
| B-030 | Fixed | Inspector | Editing an animated value while the playhead is outside the clip edited the keyframe at the clamped edge | — | Refused with a status message; values refreshed | 2026-12-07 (review 2) |

## Known limitations (not bugs; tracked as tasks)
- Display rotation metadata (phone videos) is detected but not yet applied in rendering (T1-ROT).
- Reverse playback (J) and speed shuttle are not implemented; J is unbound (T1-JKL).
- Clip `rotationDeg` is stored but not rendered, so it is not exposed in the UI (Phase 2 GPU compositor).
- Compositing is CPU-based (Phase 2: QRhi GPU).
