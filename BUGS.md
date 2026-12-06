# BUGS.md — Defects and environment issues

| ID | Status | Area | Summary | Cause | Fix / workaround | Found |
|---|---|---|---|---|---|---|
| B-001 | Fixed (workaround) | Build / Windows | vcpkg FFmpeg build failed: `LNK1104: cannot open file '...\build\vcpkg_installed\x64-windows\lib.obj'` | The vcpkg install root was inside `E:\파이널 컷`; the non-ASCII path was mangled by MSYS bash into the linker `-libpath`, splitting the argument | vcpkg install root and build dirs moved to `E:\dev\vela-build`; source accessed via ASCII junction `E:\dev\vela-src`. Documented in BUILD.md and CLAUDE.md | 2026-12-07 |
| B-002 | Fixed (pre-commit review) | Core / Timeline | `bladeAll` used `PlacedClip` pointers after erasing elements from the same vector (dangling) | Layout pointers invalidated by `erase` | Collect ids and ranges first, then mutate | 2026-12-07 |
| B-003 | Fixed (pre-commit review) | Core / Timeline | Slip of a connected clip changed its anchor offset (the clip would move in time) | Wrong formula | Slip changes `start` only | 2026-12-07 |
| B-004 | Fixed (pre-commit review) | App / Browser | Thumbnail worker used `QPixmap` off the GUI thread (undefined behavior) | Qt threading rule | Compose on `QImage` in the worker, convert on the main thread | 2026-12-07 |
| B-005 | Fixed (pre-commit review) | App / Playback | Edits during playback restarted audio from the play start | Audio and video shared one generation counter | Separate `audioEpoch_` | 2026-12-07 |

## Known limitations (not bugs; tracked as tasks)
- Display rotation metadata (phone videos) is detected but not yet applied in rendering (T1-ROT).
- Reverse playback (J) and speed shuttle are not implemented; J is unbound (T1-JKL).
- Clip `rotationDeg` is stored but not rendered, so it is not exposed in the UI (Phase 2 GPU compositor).
- Compositing is CPU-based (Phase 2: QRhi GPU).
