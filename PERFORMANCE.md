# PERFORMANCE.md

All numbers state the hardware, build type and test data. Unmeasured items are marked "not measured".
Nothing here is estimated.

## Test machines
| ID | Machine | CPU | GPU | RAM | OS |
|---|---|---|---|---|---|
| WIN-DEV | Development PC | Intel Core i5-9400F (6C/6T, 2.9 GHz, no iGPU, so no Quick Sync) | NVIDIA GeForce GTX 1660 6 GB (NVENC/NVDEC: H.264, HEVC) | 16 GB | Windows 11 Pro 10.0.26300 |
| GHA-MAC | GitHub `macos-15` runner | Apple M1 (3 vCPU, VM) | no usable GPU in VM | 7 GB | macOS 15 |
| REAL-MAC | — | not available | — | — | — |

## Targets (PRD) and status
| Metric | Target | WIN-DEV | GHA-MAC | REAL-MAC |
|---|---|---|---|---|
| Cold start to window | < 3 s | not measured | n/a | not measured |
| Idle RSS, empty project | < 500 MB | not measured | n/a | not measured |
| 1080p30 playback, single stream, dropped frames | 0 drops/min | not measured | n/a | not measured |
| Timeline edit response | < 100 ms | not measured | n/a | not measured |
| Export 1080p H.264 speed | ≥ real time | not measured | not measured | not measured |
| Memory growth over 1 h edit/export loop | none | not measured | n/a | not measured |

## Measurement procedures
- Export speed: `vela-cli export <proj> out.mp4 --codec h264` prints frames, seconds and fps.
- Decode/seek: the `vela_media_tests` timings (Catch2 `--durations yes`).
- Playback drops: the app status bar reports dropped frames after each playback stop.
- Memory: Windows `Get-Process Vela | Select WorkingSet64,PrivateMemorySize64` sampled every 60 s
  during the TEST_PLAN §5 loop.

## First CI observations (not benchmarks)
Run 47683234307. Hosted VM runners, 640×360 30 fps generated clip, 60 frames, `vela-cli export`. These show only that
export works, not production speed:
| Runner | Encoder | Frames/s |
|---|---|---|
| GHA-MAC (M1 VM) | h264_videotoolbox | 177 |
| GitHub windows-2025 | mpeg4 | 323 |
Whole test suite (53 tests): 2.9 s (Windows), 2.7 s (macOS).

## Optimization log
(no optimizations yet; baseline measurements come first, see TASKS.md T1-PERF)
