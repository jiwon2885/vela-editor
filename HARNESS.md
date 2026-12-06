# HARNESS.md — Development and verification rules

## 1. Work loop (every task)
1. Read the task in `TASKS.md` (goal, dependencies, acceptance criteria).
2. Plan, and research if needed (record sources in `RESEARCH.md`).
3. Write or extend tests **first or together with** the code.
4. Implement.
5. `./scripts/dev.ps1 test`: all tests must pass locally.
6. Run the real program for user-facing changes (`dev.ps1 smoke`, or `run` + a manual scenario,
   or `vela-cli` end-to-end).
7. Independent review: a separate review agent, or a self-review pass against this checklist.
8. Fix, then re-run the full test suite (regression).
9. Update docs (`TASKS.md` status and evidence, `PROGRESS.md`, `CHANGELOG.md`, others if affected).
10. Commit (one logical change per commit). Push, then check CI for Windows **and** macOS.

## 2. Task status definitions
| Status | Meaning |
|---|---|
| Pending | Not started |
| In Progress | Being implemented |
| Testing | Code complete, verification under way |
| Blocked | Cannot proceed; reason and attempts recorded |
| Completed | Acceptance criteria met **and** evidence recorded (test names, CI run, measurements) |

"Implemented but unverified" is **Testing**, never Completed.
macOS items verified only in CI are marked *CI-verified*. Items that need a real Mac stay
*Mac-unverified* until checked on hardware.

## 3. Verification levels
| Level | What | Where |
|---|---|---|
| L1 | Unit tests (pure logic: time, timeline, project I/O) | `vela_core_tests` |
| L2 | Media integration (generated media → decode/render/export → decode and inspect) | `vela_media_tests` |
| L3 | CLI end-to-end (`gen-test` → `new-project` → `export` → `verify`) | CI step / manual |
| L4 | GUI smoke (`--smoke-test`: window shows, event loop runs, clean exit) | CI + `dev.ps1 smoke` |
| L5 | Manual GUI scenario (import, edit, play, save, reopen, export) | Local Windows; real Mac |
| L6 | Performance and long-run stability | `PERFORMANCE.md` procedures |

Export success is never judged by the "finished" message alone. Tests decode the output and check
frame codes, duration, size, frame rate, codec and audio sync (see `TestMedia.h`).

## 4. Failure handling
- A failing build or test is never reported as success. Record it in `BUGS.md` with the exact error.
- Same problem, same approach: stop after 3 identical attempts and change strategy.
  After 10 total attempts, mark the task Blocked with cause, attempts and the remaining issue.
- Don't delete or relax a test to make it pass unless the test itself is wrong.
  If it is, explain why in the commit message.

## 5. Review checklist
- Threading: no Qt GUI objects (QPixmap, QWidget) off the main thread; every shared field guarded;
  worker threads joined on shutdown.
- Memory: decoder pools and queues bounded; no unbounded caches; FFmpeg objects freed on every path.
- Time math: no float positions; frame-aligned edits; uses `mulDiv*` for conversions.
- Errors: user-visible messages for file and encode failures; no silent failure; partial outputs deleted.
- Licensing: no GPL code or dependencies; new dependencies are recorded in `LICENSES.md`.
- UI honesty: no enabled control without a working implementation.

## 6. CI gates (GitHub Actions `.github/workflows/ci.yml`)
- Windows x64: build, ctest, CLI end-to-end, GUI smoke (offscreen), artifact.
- macOS arm64 (`macos-15`): build, ctest, CLI end-to-end incl. H.264 via VideoToolbox,
  `.app` bundle check (arm64-only, no external dylibs), ad-hoc sign, `.dmg`, packaged-app smoke.
- Hosted runners have no usable GPU/Metal. Anything GPU-related needs real-Mac verification.

## 7. Context recovery
New sessions read `CLAUDE.md` → `PROGRESS.md` → `TASKS.md` → `HARNESS.md` → `ARCHITECTURE.md`.
`PROGRESS.md` always holds: the current task, the last good build (commit plus CI run), open failures,
and the exact next command.
