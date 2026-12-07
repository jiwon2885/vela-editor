# PERFORMANCE.md

All numbers state the hardware, build type and test data. Unmeasured items are marked "not measured".
Nothing here is estimated. Medians of ≥ 3 runs; `[min–max]` gives the spread.

## Test machines
| ID | Machine | CPU | GPU | RAM | OS |
|---|---|---|---|---|---|
| WIN-DEV | Development PC | Intel Core i5-9400F (6C/6T, 2.9 GHz, no iGPU, so no Quick Sync) | NVIDIA GeForce GTX 1660 6 GB (NVENC/NVDEC: H.264, HEVC) | 16 GB | Windows 11 Pro 10.0.26300 |
| GHA-MAC | GitHub `macos-15` runner | Apple M1 (3 vCPU, VM) | no usable GPU in VM | 7 GB | macOS 15 |
| REAL-MAC | — | not available | — | — | — |

WIN-DEV is a desktop that also runs other applications; every figure below is a median of
repeated runs and the spread is shown. Build: `windows-release` preset (RelWithDebInfo, MSVC,
FFmpeg 9.1 LGPL from vcpkg). Display 60 Hz, default WASAPI audio device present.

## Targets (PRD) and status (WIN-DEV, 2026-12-07)
| Metric | Target | Baseline (5f00bec) | Now | Status |
|---|---|---|---|---|
| Start to first paint of the main window (warm cache) | < 3 s | 0.765 s [0.704–0.789] | 0.754 s [0.733–0.767] | **met** (cold start after reboot not measured) |
| Idle RSS, empty project (3 s after start) | < 500 MB | 105.4 MB | 108.6 MB (private 55.8 MB) | **met** |
| 1080p30 H.264 playback, full quality, dropped frames | 0 / min | 23.3 fps, **128 dropped** / 20 s | 29.7 fps, **0** dropped / 20 s (3/3 runs) | **met** |
| 1080p30 HEVC playback, full quality | 0 / min | 23.8 fps, 122 dropped / 20 s | 29.8 fps, 2 dropped / 20 s (2 in each run, start-up) | met after start-up |
| 4K30 H.264 playback (hardware decode) | real time | 24.0 fps, 105 dropped / 20 s | 29.3 fps, 0 dropped / 20 s | **met** (no proxies needed) |
| Timeline edit response, 1,100-clip timeline (edit + repaint) | < 100 ms | 14.6–16.1 ms | 5.8–6.3 ms | **met** |
| Export 1080p H.264 speed | ≥ real time | 39.5 fps (h264_nvenc) | 99.7 fps | **met** |
| Memory growth, render/seek/mix/export loop (10 min) | none | slope +0.18 MB/min, no growth | slope +0.57 MB/min, 2nd-half max = 1st-half max + 0.7 % | **met for 10 min** (1 h not run) |

"Start-up" frames: the first presented frame waits for the audio device to start; the
`maxFrameIntervalMs` of every run (≈ 55–75 ms for 1080p, ≈ 300 ms for 4K and 3 layers) is that
first interval (decoders opening at the play position), not a mid-playback stutter.

## Measurement tools (in the repo)
All tools print JSON; `scripts/bench_summary.py a.json [b.json]` tabulates (and compares) `bench` results.

| Tool | What it measures |
|---|---|
| `vela-cli gen-test <out> --frames 1800 --size WxH --codec h264\|hevc --detail` | Test media: frame-coded pattern plus a moving fine texture and per-frame noise (`--detail`), so files have realistic bitrates (1080p H.264 9.6 Mbit/s, 4K H.264 37.5 Mbit/s, 1080p HEVC 5.8 Mbit/s with the default NVENC rate control). Every frame code stays readable (`verify`: 1800/1800). |
| `vela-cli bench <media> [--frames 150] [--runs 3] [--only decode,seek,render,audio,export,checksum] [--encoders a,b] [--sizes full,preview,native] [--json f] [--save-scenarios dir]` | Sequential decode fps (software and `VideoDecoder::open(hardware)`), per-frame decode / GPU download / conversion time; threaded-conversion bit-exactness; random-seek latency (60 seeks); `FrameRenderer` fps at 1920×1080 and 960×540 for (a) one clip, (b) 3 stacked layers with scale/opacity/position, (c) colour correction + blur, (d) cross-dissolve, with a per-frame breakdown (setup, decode, effects, composite, transition); render checksums (FNV-1a of 30 frames per scenario, for build-to-build identity); `AudioMixer` realtime factor (plain, and with EQ + compressor + noise reduction); export fps per available encoder. `--save-scenarios` writes the scenario projects for the app benchmark. A `.vela` argument benchmarks that project. |
| `vela-cli bench-timeline [--clips 1000] [--runs 15] [--save p.vela --media file]` | Timeline edit operations on N primary clips + N/10 connected clips: the operation alone and with everything `Document::edit` adds (copies, compare, undo push, snapshot copy); layout, undo, save/load. |
| `vela-cli soak <project> [--minutes M] [--sample S]` | Loop: 60 sequential preview frames from a random point + 2 s of audio mix, 10 random full-size frames (seeks), a 2 s H.264 export every fifth iteration, a new renderer every tenth; samples private bytes / RSS every S seconds; reports the slope after the first 20 %. |
| `Vela --bench-playback <p.vela> --seconds N [--quality full\|half\|quarter] [--maximized] [--bench-out f]` | Plays through the real `PlaybackEngine` (audio device clock when present) after `--settle-ms` (2000): presented / dropped frames, effective fps, average/max and "long" (> 1.5 frames) presentation intervals, render time per frame, clock step statistics, viewer and timeline paint counts/times, process CPU (% of one core) and memory at the end. `scripts/bench_playback.sh` runs a matrix (N runs, medians; `BENCH_EXTRA=--maximized`). |
| `Vela --bench-startup [--idle-ms 3000]` | Time from process creation (OS process start time, includes DLL loading) to `main`, to the first paint of the main window, and memory after the idle time. |
| `Vela --bench-edits <p.vela> [--runs 10]` | Blade, ripple trim, insert, ripple delete through `Document::edit` plus a synchronous timeline repaint, and the undo + repaint; plain repaint at default zoom and zoomed to fit. Section `animated`: ripple delete and insert with interface animations forced on (edit incl. the layout diff, edit + first paint, every paint of the glide until the frame timer stops). |

Profiling counters used for the analysis stay in the code (a few clock reads per clip/frame):
`FrameRenderer::stats()`, `VideoDecoder::timing()`, `PlaybackEngine::stats()`,
`ViewerWidget::paintStats()`, `TimelineWidget::paintStats()` (`vela/media/Bench.h` has the process
CPU/RSS helpers). No sampling profiler was available (WPR/VS profiler not installed).

### Test data and command lines (WIN-DEV)
```
vela-cli gen-test h264_1080p30.mp4 --frames 1800 --fps 30 --size 1920x1080 --codec h264 --detail   # h264_nvenc, AAC
vela-cli gen-test h264_2160p30.mp4 --frames 1800 --fps 30 --size 3840x2160 --codec h264 --detail
vela-cli gen-test hevc_1080p30.mp4 --frames 1800 --fps 30 --size 1920x1080 --codec hevc --detail
vela-cli new-project p_1080.vela h264_1080p30.mp4      # likewise p_2160.vela, p_hevc.vela
vela-cli bench-timeline --clips 1000 --save p_1000.vela --media h264_1080p30.mp4
vela-cli bench h264_1080p30.mp4 --save-scenarios .     # h264_1080p30_{single,layers3,colorblur,dissolve}.vela
vela-cli bench h264_1080p30.mp4 --json bench_1080.json
vela-cli bench h264_2160p30.mp4 --encoders h264_nvenc,hevc_nvenc --json bench_2160.json
vela-cli bench hevc_1080p30.mp4 --encoders h264_nvenc --json bench_hevc.json
BENCH_EXTRA=--maximized scripts/bench_playback.sh Vela.exe out 20 3 p_1080.vela:full p_hevc.vela:full \
    p_2160.vela:full p_2160.vela:half h264_1080p30_layers3.vela:full h264_1080p30_colorblur.vela:full
Vela --bench-startup --idle-ms 3000                      # 3 runs
Vela --maximized --bench-edits p_1000.vela --runs 10
vela-cli soak h264_1080p30_layers3.vela --minutes 10 --sample 15
```
Baseline numbers come from commit 5f00bec plus only the measurement code (built in a separate
worktree), run on the same files the same day.

## Results (WIN-DEV)

### Playback (`--bench-playback`, 20 s, maximized window: viewer 1043×586 px, audio device clock, 3 runs)
| Project, quality | Baseline fps / dropped | Now fps / dropped | Avg render ms (base → now) | CPU % of one core (base → now) |
|---|---|---|---|---|
| 1080p30 H.264, full | 23.3 / 128 [107–129] | **29.7 / 0** [0–0] | 9.4 → 4.5 | 79 → 80 |
| 1080p30 HEVC, full | 23.8 / 122 | **29.8 / 2** [2–2] | 9.2 → 4.5 | 70 → 77 |
| 4K30 H.264, full | 24.0 / 105 | **29.3 / 0** | 23.3 → 12.2 | 314 → 319 |
| 4K30 H.264, half | 23.8 / 110 | **29.3 / 0** | 15.9 → 11.0 | 293 → 305 |
| 1080p, 3 layers (scale/opacity) | 23.8 / 114 | **29.4 / 0** | 21.3 → 10.9 | 121 → 125 |
| 1080p, colour + blur | 27.0 / 53 | **29.6 / 0** | 36.9 → 13.1 | 150 → 186 |

CPU per presented frame is lower now: the same CPU % delivers ~27 % more frames. The baseline's
drops were *not* caused by rendering (7–9 ms per frame); see optimization 1.

### Engine throughput (`vela-cli bench`, 150 frames × 3 runs; median fps)
| Measurement | 1080p H.264 base → now | 4K H.264 base → now | 1080p HEVC base → now |
|---|---|---|---|
| Decode software, native size | 229 → 311 | 57 → 69 | 238 → 341 |
| Decode software, 960×540 | 193 → 294 | 64 → 76 | 192 → 314 |
| Decode hardware (D3D11VA), native | 77 → 228 | 21 → 75 | 83 → 247 |
| Decode hardware, 960×540 | 157 → 336 | 62 → 133 | 173 → 348 |
| Seek latency software, median [max] ms | 150 [311] → 151 [310] | 603 [1265] → 602 [1283] | 140 [286] → 140 [285] |
| Seek latency hardware, median [max] ms | 72 [127] → 61 [102] | 263 [480] → 232 [384] | 65 [106] → 36 [54] |
| Render one clip 1920×1080 / 960×540 | 63 / 147 → 181 / 323 | 40 / 59 → 105 / 128 | 64 / 145 → 188 / 342 |
| Render 3 layers 1920×1080 / 960×540 | 28 / 59 → 82 / 123 | 15 / 24 → 32 / 44 | 27 / 60 → 83 / 119 |
| Render colour + blur 1920×1080 / 960×540 | 10 / 36 → 32 / 100 | 9 / 26 → 26 / 66 | 10 / 36 → 31 / 104 |
| Render cross-dissolve 1920×1080 / 960×540 | 24 / 65 → 60 / 139 | 16 / 28 → 36 / 63 | 26 / 65 → 68 / 147 |
| AudioMixer, × realtime (plain / EQ+comp+NR) | 210 / 36 → 200 / 35 | 65 / 21 → 56 / 21 | 350 / 47 → 556 / 46 |
| Export h264_nvenc (1080p sequence; 4K: 4K sequence) | 39.5 → 99.7 | 10.4 → 32.1 | 39.1 → 117.4 |
| Export h264_mf / hevc_nvenc | 38.9 → 95.4 / 39.0 → 109.1 | — / 10.5 → 33.4 | — |
| Export mpeg4 / ffv1 / prores_ks | 34.7 → 87.9 / 28.2 → 56.0 / 9.1 → 9.4 | — | — |

Pitch-preserving retime and shuttle audio (T2-PITCH, 2026-12-07; `vela-cli bench <60 s 320×180 MPEG-4 + AAC
gen-test file> --only audio --runs 3`, median × realtime, 1024-sample chunks): plain clip 792; one clip at 200 %
with Preserve Pitch (WSOLA) 129, resampled 454; 50 % Preserve Pitch 149; four stereo tracks at 150 % with
Preserve Pitch 35. Transport (`TransportAudio`, output seconds per CPU second): 2x 116, 4x 91, 8x scrub 168,
32x scrub 232, −1x 396, −4x 195. All far above real time; the stretcher's direct correlation search is the main
cost (≈ 0.6 % of one core per stretched stereo clip).

The mixer and seek code paths were not changed; their differences are run-to-run noise
(e.g. HEVC plain mixer 318–677 × in the baseline runs). prores_ks is encoder-bound (≈ 9 fps).

Per-frame breakdown, 1080p H.264 at 1920×1080 (ms, base → now): one clip total 15.6 → 5.3
(setup 2.4 → 0.7, decode+convert 12.3 → 3.8); 3 layers 36.0 → 12.2 (decode 26.3 → 9.5,
composite 7.5 → 2.1); colour + blur 101.3 → 31.0 (effects 85.2 → 25.4); dissolve 40.6 → 16.4
(transition 9.6 → 3.6). Hardware decoder per frame now (1080p, native): decode 0.4, GPU download
1.4, conversion 2.7 (was 9.9).

### Timeline operations
`vela-cli bench-timeline --clips 1000` (1,100 clips, 15 runs, median ms; unchanged code):
insert 0.31 (1.12 with the Document work), append 0.38 (1.08), blade 0.25 (1.04), ripple trim end
0.03 (0.88), ripple delete 0.05 (0.89), move 0.08 (0.90), undo 0.23, layout 0.025, sequence
copy 0.17, project copy 0.21, save 8.7, load 6.6.

`Vela --maximized --bench-edits p_1000.vela` (edit through `Document::edit` + synchronous timeline
repaint, median of 10 [max]): baseline blade 16.1 [22.8], ripple trim end 15.9 [16.2], insert 14.8
[16.9], ripple delete 14.6 [16.0], undo + repaint ≈ 14–16; timeline repaint alone 11.5. Now: blade
5.8 [7.7], ripple trim end 5.9 [9.9], insert 6.3 [8.9], ripple delete 6.2 [7.3], undo + repaint
5.2–5.7; repaint alone 2.0.

### Interface motion (T2-MOTION, 2026-12-07)
Interleaved A/B on WIN-DEV: baseline = commit 8c77b62, "motion" = the T2-MOTION working tree, both built in
the same `windows-release` tree and run alternately (base, motion, base, …) on the same files; maximized
window, 1,100-clip project `p_1000.vela` zoomed to fit for the edits. Benchmarks run in automation mode, so
animations are off unless forced (the `animated` section). Medians [min–max] of per-run medians.

`Vela --maximized --bench-edits p_1000.vela --runs 10` (5 runs each):
| Measurement (ms) | Baseline | Motion, animations off | Motion, animations on |
|---|---|---|---|
| Repaint, default zoom | 2.16 [1.95–2.25] | 2.03 [1.94–2.12] | — |
| Repaint, zoomed to fit (1,100 clips visible) | 1.96 [1.78–2.26] | 1.87 [1.81–1.94] | — |
| Ripple delete: edit / edit + repaint | 1.12 / 5.94 | 1.10 / 5.70 | 1.67 / 6.37 |
| Insert: edit / edit + repaint | 1.48 / 6.53 | 1.55 / 6.74 | 1.71 / 6.53 |
| Blade / ripple trim end: edit + repaint | 5.65 / 5.81 | 5.83 / 5.85 | — |
| Paint per frame during the glide (all 1,100 clips interpolated) | — | — | 2.04 [1.91–2.11] (delete), 2.08 [1.88–2.24] (insert); max 7.9 of 8,284 frames |
| Glide length until the frame timer stops | — | — | 187 (190 ms duration) |

With animations off the paths are the same work (the layout diff is skipped entirely); the differences are
within the run-to-run spread. With animations on an edit costs ~0.5 ms more (layout diff by clip id + keeping
the previous snapshot) and a glide frame costs about the same as a static repaint, so a 60 Hz glide uses
~12 % of one core for 190 ms on this 1,100-clip worst case.

`Vela --maximized --bench-playback <p> --seconds 20` (3 runs each; audio device clock):
| Project | fps base → motion | Dropped | Timeline paint avg ms base → motion | Timeline paint max ms | CPU % of one core base → motion |
|---|---|---|---|---|---|
| `p_1080.vela` (one 60 s 1080p clip) | 29.67 → 29.75 | 0 / 0 | 1.09 [1.08–1.10] → **0.43** [0.42–0.44] | 2.12 → 1.60 (one run 5.9) | 80.1 [73–82] → 72.1 [70–76] |
| `p_1000.vela` (1,100 clips) | 29.79 → 29.78 | 0 / 0 | 0.77 [0.75–0.78] → **0.31** [0.29–0.32] | 2.06 → 1.06 | 65.8 [65–66] → 58.9 [58–60] |

Playback moves the playhead on every presented frame (~32 paints/s, unchanged). The timeline now repaints only
the strips under the old and the new playhead (and draws only the clips crossing them); a page turn or any
animation still repaints everything. The animation timer runs only while something moves (`isAnimating()`),
so an idle timeline has no timer (GUI test `on the real clock a glide ends by itself and the frame timer stops`).
Not measured: a real Mac (120 Hz ProMotion ticker, Retina paint cost).

### Memory soak (`vela-cli soak h264_1080p30_layers3.vela --minutes 10 --sample 15`)
Private bytes sampled at iteration boundaries (the renderer holds up to 6 hardware decoders; a new
renderer every 10th iteration frees them, so the curve oscillates):
| Build | Iterations / frames / exports (failures) | Slope after warm-up | Private MB median / max (1st half max → 2nd half max) | RSS MB median / max |
|---|---|---|---|---|
| Baseline | 143 / 10,010 / 29 (0) | +0.18 MB/min | 1009 / 1570 (1534 → 1570) | 493 / 643 |
| Now | 214 / 14,980 / 43 (0) | +0.57 MB/min | 1330 / 1725 (1713 → 1725) | 610 / 738 |

No monotonic growth in either build. The working set of this (extreme: 6 + 3 hardware decoders
at 1080p) loop is higher now: compared at the same iteration (same random sequence) private bytes
are ~60–150 MB higher. Software decoding (`VELA_HWDEC=0`) shows no difference (median 496 vs 493 MB),
so it comes from the hardware path: two reserved surfaces per decoder (`extra_hw_frames`), the
held current/look-ahead surfaces and the reused download buffer, plus the bounded image pools.
`VELA_SWS_THREADS=1` changed it by < 50 MB. The decoder image pool was reduced from 2 to 1 free
buffer after this measurement. Playback RSS at the end of 20 s: 1080p 325 → 343 MB, 4K 785 →
801 MB (base → now).

## Optimization log
Rules: measured first; one change at a time; full test suite after each (197 tests, 3 opt-in
skips, all passing); preview and export keep the same algorithms. Output identity was checked
on identical data: render checksums of 30 frames × 4 scenarios × 2 sizes for all three media
(24/24 identical to the baseline build), and full 60 s exports with FFV1 and MPEG-4 decode to
identical frames (`ffmpeg -f framemd5`, 1810 lines) and identical audio (MD5) in both builds.

1. **Playback clock smoothing** (`Playback.cpp`, `clockNow`). Measured: rendering took 7–9 ms
   per frame yet 1 frame in 5 was dropped. The clock statistics showed the audio-device position
   advancing only ~24 times/s in 42.7 ms (2048-sample) steps on WASAPI, so some 30 fps frames
   fell on the same step and were dropped. Now the clock advances with the wall clock between
   device updates, capped at 1.25 observed steps (an underrun still stops it), never backwards,
   re-anchored at every update (audio stays master). 1080p: 23.3 → 29.7 fps, dropped 128 → 0
   per 20 s; same result for HEVC, 4K and layered projects (table above).
2. **Playhead update rate** (`Playback.cpp`). With a smooth clock, `positionChanged` (timeline,
   timecode, Inspector) fired on every 4 ms tick: 3,484 timeline repaints in 15 s and CPU
   69 % → 120 % of a core. It now follows presented frames (fallback every 40 ms): ~32
   repaints/s, CPU 80 %.
3. **Threaded colour conversion** (`Scale.h/.cpp`, `VideoDecoder::convert`,
   `MediaWriter::writeVideo`). swscale contexts are initialised with `threads` and run through
   `sws_scale_frame` (output sliced over threads; same filters: bicubic, same colour matrices).
   NV12 (hardware frames) → RGBA has no fast path and took 9.9 ms at 1080p / 41.8 ms at 4K;
   now 3.2 / 14.8 ms. 4K → 960×540 bicubic 10.5 → 3.8 ms. Bit-identical: checked by
   `vela_media_tests` (single vs 4 threads, native/down/odd/up sizes) and by `bench`
   (`conversionThreadsBitExact`: 0 of 30 frames differ, software and hardware, all three media).
4. **Lazy hardware download** (`VideoDecoder::downloadFrame`). GPU surfaces are downloaded only
   when converted; frames decoded on the way to a seek target are never downloaded. The download
   buffer is reused. Hardware seek median 72 → 61 ms (1080p H.264), 65 → 36 ms (HEVC),
   263 → 232 ms (4K). `extra_hw_frames = 2` reserves the two held surfaces.
5. **Frame buffer recycling** (`ImagePool.h`; decoder output, renderer output). New 8 MB
   (1080p) images per frame cost a zero fill and page faults. Buffers return to a bounded pool
   (decoder 2, renderer 3 free buffers) when the last reference is released (any thread). Render
   setup 2.4 → 0.7 ms; 1080p software conversion 2.2 → 1.0 ms.
6. **Parallel pixel loops** (`Parallel.h/.cpp`, `Effects.cpp`, `Render.cpp`). One bounded worker
   pool (min(hardware threads, 8) − 1 workers + the caller; `VELA_THREADS` overrides) runs rows
   (blur vertical passes: column ranges) of compositing, transitions and every effect. Each
   pixel gets the serial arithmetic, so results do not depend on the thread count. 3-layer
   composite 7.5 → 2.1 ms; blur+colour 85 → 36 ms.
7. **Blur scratch reuse** (`Effects.cpp`, `FloatScratch`). The two float planes of a blur
   (25 MB each at 1080p) were allocated and zeroed per frame: effects 36.5 → 25.4 ms at 1080p,
   9.0 → 5.8 ms at 960×540. At most 128 MB stays cached (none at 4K: too large).
8. **Transition buffers** (`Render.cpp`). The two sides are reused per nesting level, and the
   opaque full-frame mix is written straight into the output (compositing it was a plain copy).
   Transition 9.6 → 3.6 ms at 1080p.
9. **Effect copy reuse** (`Render.cpp`). The copy of a decoded frame that effects modify reuses
   a per-level buffer (part of the effects numbers above).
10. **Export pipelining** (`Export.cpp`, `RenderAhead`). Rendering runs on its own thread up to 3
   frames ahead of conversion/encoding (same renderer, same frames, same order). With 3 and 5:
   h264_nvenc 1080p 39.5 → 99.7 fps, 4K 10.4 → 32.1 fps; exported frames identical.
11. **Timeline repaint of tiny clips** (`TimelineWidget.cpp`). Clips < 6 px wide are drawn as a
   plain rectangle instead of an anti-aliased rounded path (corners, names, filmstrip and badges
   cannot show at that width). 1,100-clip repaint 11.5 → 2.0 ms; edit + repaint 15–16 → 6 ms.

Measured and not changed:
- *Timeline core operations*: ≤ 0.4 ms for 1,100 clips (≈ 1 ms with the Document copies);
  `layoutSequence` 25 µs, `sequenceDuration` 26 µs: per-frame layout calls are not a bottleneck.
- *AudioMixer*: 200× realtime plain, 35× with noise reduction (1080p file): per-call layout and
  allocations are irrelevant at these margins.
- *Software vs hardware decode policy*: after items 3–5 hardware decoding is faster at preview
  sizes (1080p 336 vs 294 fps, 4K 133 vs 76 fps), seeks 2× faster and uses less CPU; software is
  faster only at native size (1080p 311 vs 228 fps). Preview and export keep hardware decoding.
- *Preview-only bilinear scaling*: not needed (bicubic conversion is now 1.3–3.8 ms) and it
  would make preview differ from export.
- *MediaCache LRU `std::find`*: at most a few thousand 16-byte key comparisons per thumbnail hit;
  not visible in the timeline paint times above (2.0 ms for 1,100 clips).
- *Parallel render-ahead with several renderers*: each renderer would need its own decoders
  that decode every frame (inter-frame codecs), multiplying decode work; with items 3–6 a single
  renderer has 2.5–7× headroom at 30 fps for the measured cases.

## Release 0.1.1 pass (WIN-DEV, 2026-12-07)

**Builds.** *Base* = commit e0e0df4 plus only the new measurement tooling (`vela-cli new-multicam`, the retimed
scenario, project checksums/transport in `bench <project>`, `Vela --bench-playback … --rate R --angle-viewer`,
`AngleViewer::imagesReceived/openDecoders`), built and copied to `E:\dev\vela-baseline-bin`. *New* = this pass
(B-031…B-038 fixes + the optimizations below), copied to `E:\dev\vela-new-bin`. Both run alternately (base, new,
base, …) on the same files; app runs `--maximized`, audio device clock, 3 runs each, medians [min–max].
The app matrix ran before three late changes: the review fixes to FCPXML import, the Angle Viewer requesting the
presented frame time and skipping work while minimized, and the codec reset in `AudioDecoder::forgetPosition`
(see 3 below). None of them is on the measured video paths; the audio numbers below were re-measured with the
final build.

**New test data.** 3 more 60 s 1080p30 H.264 angles (`gen-test … --detail --seed 2|3|4`), 4K angles as hard links
of `h264_2160p30.mp4`:
```
vela-cli new-multicam mc4.vela --cut-every 2 h264_1080p30.mp4 h264_1080p30_s2.mp4 h264_1080p30_s3.mp4 h264_1080p30_s4.mp4
vela-cli new-multicam mc4_4k.vela --cut-every 2 uhd_1.mp4 uhd_2.mp4 uhd_3.mp4 uhd_4.mp4     # 4 angles, 29 cuts, 60 s
vela-cli bench h264_1080p30.mp4 --save-scenarios .     # + h264_1080p30_retimed.vela: 30 x 2 s clips at
                                                       #   50/75/125/150/200/80 % + 30 connected 1 s clips at 125 %,
                                                       #   all Preserve Pitch (two stretchers at once, re-anchored every second)
Vela --maximized --bench-playback <p> --seconds 20 [--rate 2|8] [--angle-viewer] --bench-out f.json
Vela --bench-startup --idle-ms 3000;  Vela --maximized --bench-edits p_1000.vela --runs 10
vela-cli bench h264_1080p30.mp4 --only audio,export,render --encoders h264_nvenc   # 2 runs each build
vela-cli bench h264_1080p30_retimed.vela --only audio,render;  vela-cli bench mc4.vela --only render
```

### Playback (`--bench-playback`, 20 s unless noted)
| Scenario | fps base → new | Dropped base → new | CPU % of one core base → new | Private MB base → new | Notes |
|---|---|---|---|---|---|
| 1080p30 H.264 (`p_1080`) | 29.7 → 29.7 | 0 → 0 | 70 [69–71] → 66 [63–69] | 356 → 349 | unchanged path |
| 4K30 H.264 (`p_2160`) | 29.3 → 29.2 | 0 → 0 | 286 [280–287] → 299 [296–303] | 859 → 866 | unchanged path; within the 4K spread seen before |
| 1080p 3 layers | 29.4 → 29.4 | 0 → 0 | 104 → 106 | 505 → 507 | layers keep separate decoders |
| 1080p colour + blur | 29.7 → 29.7 | 0 → 0 | 181 → 177 | 371 → 367 | |
| **Multicam 4 × 1080p**, cut every 2 s (`mc4`) | 29.8 → 29.8 | 0 → 0 | 53 [51–57] → 57 [53–57] | **509 → 399** | max render at a cut 176 → 180 ms (a 2 s GOP seek) |
| **Multicam 4 × 1080p + Angle Viewer** | 29.8 → 29.8 | 0 → 0 | **191 [190–193] → 103 [100–110]** | **764 → 545** | thumbnail sets/s 31.2 → 14.8 (throttled), 4 decoders |
| **Multicam 4 × 4K + Angle Viewer** (12 s) | 23.9 → 26.3 | 51 → 32 | **404 [375–442] → 204 [200–205]** | **2095 → 1328** | thumbnail sets/s **0.0 → 9.7** (B-032: frozen before) |
| **Shuttle 2x** (`p_1080`, 15 s) | 58.5 → 57.8 | 9 → 22 | 115 → 113 | 345 → 347 | every frame is still rendered at 2x (60/s) |
| **Shuttle 8x** (`p_1080`, 5 s) | 104.7 → 51.8 presented/s | **509 → 2** | **250 [250–255] → 177 [176–188]** | 356 → 358 | rendered/s 110 → 54 (60 cap) |
| **60 retimed Preserve-Pitch clips** 1x | 29.6 → 29.6 | 5 → 5 | 187 → 186 | **681 → 567** | |
| 60 retimed clips, shuttle 2x (12 s) | 49.3 → 52.1 | 110 → 81 | 335 → 320 | 685 → 570 | cut seeks (≈ 350 ms max render) remain the limit |

Startup (3 runs): first paint 0.741 [0.731–0.756] → 0.766 [0.739–0.841] s, idle RSS 113.8 → 113.9 MB (private
56.9 → 57.1). Edits on `p_1000.vela` (edit + repaint, median of 10 per run, median of 3 runs, ms): blade 5.53 →
5.60, insert 5.94 → 6.38, ripple delete 5.68 → 5.69, ripple trim end 5.60 → 5.47, undo 4.88 → 4.90, repaint 2.03 →
1.93. Startup and edits do not touch changed code; the differences are within their spread.

### Engine (`vela-cli bench`, 2 runs per build, medians)
| Measurement | Base | New |
|---|---|---|
| AudioMixer, 1080p file: plain / EQ+comp+NR | 208 / 37.6 × realtime | 210 / 36.8 |
| Preserve Pitch 200 % / 50 % / resampled 200 % / 4 tracks at 150 % | 115 / 146 / 349 / 32.5 | 116 / 142 / 326 / 32.8 |
| Transport on the 1080p file: 2x / 4x / 8x / 32x / −1x / −4x | 46 / 41 / 110 / 51 / 36 / 112 | 46 / 40 / 113 / 51 / 36 / 117 |
| **Retimed project (60 Preserve-Pitch clips), mix** | **13.0 × realtime** | **71.6** (final build, 2 runs: 71.1, 72.1) |
| **Retimed project, transport 2x / 8x** | **6.0 / 1.8** | **28.4 / 19.7** |
| Retimed project render 1920 / 960 fps | 105 / 156 | 107 / 146 |
| **Multicam `mc4` render 1920 / 960 fps** (150 frames × 3) | **146 / 207** (private 198 MB) | **163 / 248** (166 MB; 3 decoder opens) |
| Render single / 3 layers / colour+blur / dissolve at 1920 | 225 / 71 / 34 / 89 | 214 / 72 / 34 / 88 |
| Export h264_nvenc 1080p | 109 fps | 113 fps |

The single-clip render difference (225 vs 214 fps) is run-to-run spread (base runs 224–226, new 200–228); the
code path of a single clip only adds the per-frame asset count (≤ a few map inserts).

### What was changed and why
1. **Pitch-preserved clips reuse audio decoders** (`AudioMixer::spareDecoders_`, `AudioDecoder::forgetPosition`).
   Measured: the retimed project mixed at 13x realtime although one stretched clip mixes at 115x; with Preserve
   Pitch off the same project mixed at 220x. The WSOLA search was not the cost: every clip instance opened its own
   `AudioDecoder` (`avformat_open_input` + `avformat_find_stream_info` on a 1080p H.264 file) at each cut, and at 8x
   shuttle a cut passes every 0.25 s of output (1.8x realtime: close to underrunning). Ended entries now leave their
   decoder in a bounded spare list (4) for the next clip of the same file. `forgetPosition` also rebuilds the codec
   context and resampler: a merely flushed AAC decoder keeps its noise-substitution generator state, which changed
   samples (found by the export comparison below, max difference 1e-3, before the codec reset was added).
2. **Renderer seeks an idle decoder instead of opening another** (`FrameRenderer::acquireFile`). A candidate more
   than 2 s away used to trigger a new decoder (up to 6 hardware decoders) at every cut back to a file: multicam
   angle changes, A/B edits, many cuts from one recording. Now a new decoder is opened only if the candidate served a
   clip in the previous frame *and* another clip of this frame reads the same file (layers, a dissolve of the same
   file; compound contents count as unknown → old rule). `mc4` CLI: 3 decoder opens instead of one per cut back.
3. **Shuttle renders at most 60 frames/s** (`PlaybackEngine::kMaxShuttleFps`). At 8x of 30 fps the video worker
   rendered ~110 frames/s (the viewer repaints at 60 Hz) and caught up by skipping ~100 "dropped" frames/s. Above 1x
   it now renders every n-th frame (n = ⌈|rate| × fps / 60⌉); 1x is unchanged.
4. **Angle Viewer** (with B-032/B-033): complete sets, ≤ 15 requests/s while playing, decoders released on hide,
   hardware decoding (same policy as playback; falls back to software), 2 decoder threads. 4 × 4K angles were
   impossible in software on this CPU (each set fell further behind until every request seeked: 0.36 sets/s in a
   software trial vs 8.8 with hardware decoding). Cost: a hardware decoder holds its surface pool (~70 MB at
   1080p), still less in total than before because of 2.

Measured and not changed: the WSOLA correlation search (one stretched stereo clip 115x realtime, < 1 % of a core;
coarse-to-fine search would change splice points for no measurable gain), the multicam cut stall (≈ 180 ms at
1080p, 650 ms at 4K: the seek decodes up to a 2 s GOP; the 8-frame render-ahead hides it at 1080p, at 4K the cut
drops ~5 frames — decoding the next angle ahead of a cut, or proxies, would be the fix), 4K playback with the
Angle Viewer open still drops frames (GPU decode of 5 × 4K streams + downloads).

### Output identity
- Render checksums (FNV-1a, 30 frames × 4 scenarios × 2 sizes) of `h264_1080p30`, `h264_2160p30`, `hevc_1080p30`:
  24/24 identical base vs new. Project checksums (10 frames at 0, 1/3, 2/3 × 2 sizes) of `mc4`, `mc4_4k`,
  `retimed`, `layers3`, `dissolve`: 30/30 identical.
- Exports (`vela-cli export … --codec ffv1 --size 960x540`, 60 s) of `mc4.vela` and `h264_1080p30_retimed.vela`:
  `ffmpeg -f framemd5` 1800/1800 frames identical; decoded audio MD5 identical (mc4 `a44aa90b…`, retimed
  `a104479d…`; the retimed audio differed before the codec reset in 1, see above).
- Tests: media `renderer: cutting between angles or parts of one file reuses (seeks) its decoders; layers still get
  their own` (pixels equal to a fresh renderer, 2 opens for a 4-cut two-angle multicam, 1 for 5 cuts in one file,
  ≥ 2 decoders for two layers), `mixer: a pitch-preserved clip after another of the same file reuses its decoder with
  identical samples` (bit-identical to a fresh mixer, 2 opens for 3 clips); GUI `fast shuttle renders no more frames
  than the display can show; 1x renders every frame`.

Not measured: a real Mac (VideoToolbox thumbnails, ProMotion), cold start, soak with the new decoder pools (the
pools are bounded: spare audio decoders 4, Angle Viewer max(8, angles), renderer 6 as before).

## Remaining work and limits
- **GPU compositing** (QRhi: D3D11/Metal) would remove the GPU→CPU download (1.4 ms 1080p,
  5 ms 4K per frame) and the CPU conversion/compositing; 4K playback uses ~3 cores now. Largest
  remaining cost; planned (ARCHITECTURE.md §2).
- **Software seek latency** is GOP-bound (2 s GOP: median 150 ms 1080p, 600 ms 4K); hardware
  decoding is the default. A frame cache for scrubbing (recently shown frames) is not built.
- **4K memory**: 4K playback ends at ~800 MB RSS in both builds (bounded; not yet broken down
  by owner). Each hardware decoder costs on the order of 80–100 MB of private bytes (soak:
  hardware vs software decoding 1009 vs 496 MB median), so the decoder pool sizes (renderer 6,
  thumbnails 4 idle software decoders) are the levers to look at first.
- **Cold start** (first launch after boot) and **real-Mac** numbers are not measured. All
  numbers here are Windows-only (WIN-DEV). The code is portable C++ (no intrinsics); the
  thread pool and swscale threading work the same on macOS, hardware download there is
  VideoToolbox (not measured).
- Playback start-up: the first frame interval after pressing play is 55–75 ms (1080p) and
  ≈ 300 ms (4K, 3 layers): decoders reopen/seek at the play position and the audio device starts.
