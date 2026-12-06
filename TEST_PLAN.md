# TEST_PLAN.md

## 1. Automated suites
| Suite | File | What it proves | Pass criteria |
|---|---|---|---|
| Time | `tests/test_time.cpp` | Exactness of the tick clock for all standard frame/sample rates, overflow safety, timecode/rational formatting | All assertions pass |
| Timeline | `tests/test_timeline.cpp` | Magnetic behavior: spec tests T1–T4, T6–T17, T20, T22–T24, T29 + Blade All, Blade tool on connected clips, media limits, trailing gaps, 29.97 long timeline alignment | Exact frame positions as in fcp-behavior.md §12 |
| Project I/O | `tests/test_projectio.cpp` | Lossless JSON round trip, atomic save (non-ASCII path), damaged/foreign/newer files rejected, relative relink after moving a folder, offline media | All pass |
| Media | `tests/test_media.cpp` | Probe accuracy; damaged/missing files fail cleanly; sequential and random-seek frame accuracy; 29.97 decode; sample-accurate audio; edited timeline renders the right source frames; export → reload → frame codes and A/V sync exact; cancel deletes partial file; H.264 platform export (skipped with reason if no encoder) | All pass; skips listed in the CI log |
| Compound clips, blend modes, masks | `test_timeline.cpp` (`compound:` cases), `test_projectio.cpp`, `test_fcpxml.cpp`, `test_media.cpp`, `test_effects.cpp` (`[blend]`, `[mask]`) | Core: New Compound Clip from a contiguous range (positions, contents and connected clip inside), refusals (non-contiguous, empty, no project), Break Apart restores exact positions, trim/slip limits = the contents, a trimmed compound breaks apart into its visible window (connected clip overlapping the window kept), connected-clip compounds keep positions and lanes, recursion guard (direct, through another compound, nested in children), shared definitions and Reference New Parent Clip, instances follow their contents' length, undo, pruning. I/O: JSON round trip (format 3, blend modes inside and outside), v2 still written without compounds, self-containing compound rejected. FCPXML: `<media><sequence>` + `<ref-clip>` round trip (two instances, trimmed start, connected clips inside and on the instance), FCP `tcStart` mapping, multicam warning. Render: compound frames pixel-identical to the contents (incl. a scaled PIP inside), trimmed and nested compounds, two instances, the compound clip's own mask effect; multiply blend on real frames. Audio: compound mix equals the contents within 1e-6 (chunked), compound volume ×0.5 at −6.02 dB, two simultaneous instances sum exactly. Compositing: every blend mode against the W3C formula (±1), hand-checked multiply, 50 % opacity, scaled path; straight-alpha correctness on transparent canvases. Masks: alpha inside/outside, feather ramp values, invert, rotation, alpha multiplied, keyframed size | All pass |
| GUI (compound) | `tests/test_gui.cpp` | New Compound Clip (Alt+G) with undo/redo; double-click opens it (breadcrumb, Back button, snapshot shows the contents); blade inside with its own undo; Back returns; rendered frames; Break Apart Clip Items gives the pieces; editing inside one instance changes both instances (length follows), Reference New Parent Clip separates one, save/reopen keeps both definitions; Inspector blend-mode combo with undo; ellipse mask renders transparent corners | All pass |

| Audio effects | `tests/test_audiofx.cpp` (in `vela_media_tests`, tag `[audiofx]`) | Registry sanity (ranges, neutral defaults, signatures). EQ: +12 dB peak at 1 kHz measures 12 ± 1 dB, 100 Hz / 10 kHz within ±0.5 dB; shelves ±6 dB at 20 Hz / 16 kHz. High/low-pass: ≥ 35 dB down a decade away, −3 dB at the cutoff, 12 dB/octave. Compressor static curve: −10 dBFS sine, threshold −20, ratio 4 → −17.5 ± 1 dB; below threshold + makeup exact. Limiter: no sample above the ceiling on noise with +12 dB bursts; quiet input untouched. Noise reduction: 1 kHz tone bursts in white noise → SNR +≥ 6 dB (measured +14.5) and tone level within 1.5 dB; amount 0 = pure compensated delay (latency 1024). Chunk-size independence of a 7-effect chain with keyframes (one call vs random chunks of 1–37 and 1–1500 samples, < 1e-4). Project JSON round trip (audioEffects with keyframes, disabled effect, masterLimiter; absent keys = defaults). Timeline: split keeps, join needs equal audio effects. Mixer on generated PCM media: gain −12 dB, effect before volume, bypass when disabled, low-pass; latency compensation sample-aligned (one call, 1024 and 1600-sample chunks, seek); chunk independence of a chain with fades; seek priming matches continuous rendering (< 1e-3); master limiter ≤ −1 dBFS, hard clip when off; export (FFV1/PCM) audio equals the preview mixer within 16-bit quantisation | All pass |
| GUI (audio) | `tests/test_gui.cpp` | Inspector Audio Effects: add menu lists every audio effect, add Gain, −12 dB through the spin box changes the mix by −12 ± 0.2 dB, keyframe toggle, enable checkbox bypasses; Effects browser Audio category (Apply disabled without a clip with audio; adds Compressor; video effects unaffected); reorder/remove; every step one undo; save/reopen keeps audio effects. Level meter: ≥ 20 updates in 1.2 s of playback, peak > −30 dBFS and RMS > −40 dBFS from the test tone, falls to the floor after stopping, clip indicator latches and resets on click (runs with or without an audio device: without one the wall clock drains the mixer ring). Master limiter setting undo | All pass |
| Proxy media | `tests/test_media.cpp` (`proxy …` cases), `tests/test_projectio.cpp` | Proxies of 30 and 29.97 fps sources (640×360 → 320×180): same frame rate and duration as the original, no audio, `.mov`, progress per frame ending at 1.0, every frame code exact sequentially and at random/mid-frame seeks, no temporary file left; every codec of the platform plan forced in turn is frame-exact; an edited timeline (trimmed, 50 % retimed, three clips) renders identical frame codes with proxies on and off; a proxy really is shown (pointed at a differently coloured clip) and export still matches the original; a missing proxy falls back with no proxy decoder; cancel leaves an empty folder; missing source fails with a message. I/O: proxy path saved and re-resolved relative to a moved project folder; no keys when there is no proxy. Effect chain preset JSON round trip | All pass |
| GUI (proxy, queue, preferences) | `tests/test_gui.cpp` (isolated QSettings per test) | Create Proxy Media returns at once and edits continue while it runs; proxy written to the cache folder (unsaved) and to `<project>.vela-proxies` (saved, path saved); 60/60 proxy frame codes; viewer combo switches to proxies (same frame code, different pixels than the original render, which matched bit-exactly before); export with proxy preview on reads the originals (640 px); Remove Proxy Media deletes the file once the preview releases it and the viewer shows the original again; cancel leaves no proxy or partial file. Render queue: job 1 queued through File > Export… → Add to Queue, then the timeline is edited and job 2 queued; both render in the background; job 1 has 90 frames (its snapshot), job 2 180 frames, frame codes exact; duplicate output refused while pending; a job cancelled before it starts writes nothing; status bar progress shown while busy; panel rows/status, Remove and Clear Finished. Shortcuts: remap Blade (keyboard path works), refuse a conflict with the reason, dialog search, declined and accepted swap, all keys unique, persisted into a new window, Reset All, export/import preset, duplicate preset refused, single reset. Workspaces: Color/Audio/Default panel states, a saved layout restores panels and splitter sizes (±2 px), built-in names reserved, menu check marks, persisted and removable. Presets: effect chain (video + audio, keyframes) saved from one clip and applied to a trimmed clip (keyframes re-based, rendered grey after the animation), one undo step, listed by another browser, removable; export preset saved, listed after the built-ins, re-selected in a new dialog, deletable, built-in names reserved | All pass |
| AI | `tests/test_ai.cpp` (`vela_ai_tests`, prefix `ai:`) | Silence: tone/silence/tone file → one range at 1.1–1.9 s (±1 frame); timeline gap → range ±1 frame, Remove Silence leaves 2.2 s; pure level analysis and multi-range removal. Scenes: exported two-clip timeline → exactly one cut at frame 45 (±1), blade applied to a clip; no false cuts on a slowly varying clip with sync flashes; flash rejection. Loudness: −20 dBFS 1 kHz sine = −23.0 LUFS mono / −20.0 stereo (±0.2); normalization to −14/−16/−23 within ±0.5 LU after re-measuring; peak-ceiling math. Reframe: tracker follows a moving bright square (±0.08 of frame width); fill-scale/position math; Create Short end-to-end (1080×1920, 3.0 s, positionX keyframes change sign as the subject crosses, monotonic progress, cancel). Fillers (en/ko rules), cues (frame-aligned, split, non-overlapping), model catalog, NL parser (Korean + English). Whisper: damaged model fails cleanly; real transcription only with env vars (below) | All pass; the env-gated whisper test is SKIPPED with a message otherwise |
| GUI (AI) | `tests/test_gui.cpp` | AI panel Remove Silence button and the Korean command "무음 제거" → one undo step each, confirmation declined = no change, speech buttons disabled with a reason when no model is installed; speed/fade commands on the clip under the playhead; Create Short adds a 1080×1920 sequence with unique ids, sequence switcher, separate undo per sequence, save/reopen keeps both; model download via a local `file://` URL is atomic and SHA-256 checked (wrong hash leaves nothing). With the whisper env vars: Add Captions from speech through the panel, undo, Remove Fillers finds none in jfk.wav | All pass |

Run: `./scripts/dev.ps1 test` (Windows) or `ctest --preset macos-arm64`.

**Real speech recognition (opt-in).** Unit tests never download. To run the whisper tests, download
`ggml-tiny.bin` (https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin, SHA-256
`be07e048…1e6b21`) and whisper.cpp's `samples/jfk.wav`, then set `VELA_TEST_WHISPER_MODEL` and
`VELA_TEST_SPEECH` to their paths. CI (Windows) does this with a cached download and gates on it; the macOS
CI step is informational until the Metal path is verified on a real Mac. CLI check:
`vela-cli transcribe jfk.wav --model ggml-tiny.bin --lang en --srt out.srt`.
`VELA_TEST_MODEL_DOWNLOAD=1` additionally runs a real HTTPS download of ggml-tiny.bin through `ModelManager`
(redirects, size and SHA-256 check, atomic rename); off by default.

## 2. Test media
Generated by the code (`vela-cli gen-test`, `generateTestMedia`), so no binary fixtures are needed:
- Every frame carries its index as a 16-block binary code (15 bits + parity). It survives lossy codecs
  and scaling.
- Sync flash (white square) and a 10 ms audio burst at every N-th frame give an exact A/V sync check.
- Variants: 30, 29.97, 24, 25, 60 fps; 320×180 to 4K; MPEG-4/AAC, FFV1/PCM (lossless).

Still to add (tracked in TASKS.md): VFR sources, multi-track audio, 44.1 kHz sources, long (1 h+) files,
large 4K HEVC files, truncated/corrupted files, unsupported containers, still images, rotated phone video.

## 3. Output verification rules
An export is correct only if **all** of these hold (automated in `test_media.cpp` / `vela-cli verify`):
file exists and probes; codec, size and frame rate are as requested; the frame count equals the timeline
duration; every frame code matches the expected source frame; the audio burst lands on the expected
sample (±0 for PCM, ±1 ms for AAC); there are no unreadable frames.

## 4. Manual GUI scenario (L5), run before each milestone
1. Launch; drag 2 videos and 1 audio file onto the window. Thumbnails appear and the info tooltip is right.
2. Select a clip and press E. Select another and press E. The viewer shows the first frame.
3. Space plays with audio in sync; it stops at the end. ←/→ step one frame; ↑/↓ jump between edits.
4. Ctrl+B at the playhead. Delete the left part: the timeline closes the gap.
5. Drag a clip end: ripple trim. With the Trim tool (T), drag an edit point (roll), a clip body (slip),
   and Alt+drag (slide).
6. Q connects a clip above. Drag it along: it re-anchors. Delete its parent: it is deleted too. Undo restores it.
7. Inspector: set opacity 50%, scale 50%, volume −12 dB. The preview reflects them.
8. Save, close, reopen: identical timeline. Move the project folder together with its media and reopen:
   the media are still online.
9. Export H.264 1080p. The progress and ETA update. Cancel once (no file is left). Export again and play
   the file in the OS player.
10. Kill the process while dirty. Relaunch: the recovery prompt restores the edits.
11. Select a long clip in the browser, File > Create Proxy Media: the status bar shows progress while you keep
    editing. Switch the viewer combo to Proxy Media: playback is smoother and shows the same frames. Export:
    the file is full resolution.
12. Export dialog > Add to Queue twice (change the timeline in between). Keep editing; the Render Queue
    window shows progress and ETA; both files play and the first lacks the later change. Quit while one is
    rendering: choose Wait, then Cancel.
13. Edit > Customize Shortcuts: give Blade Ctrl+T (confirm the swap), restart: the change is kept. View >
    Workspaces > Color shows the scopes; save a workspace, switch, switch back.

## 5. Stability, performance and platform (later phases)
- Long-run: 2 h scripted edit/playback/export loop; RSS sampled every minute; no monotonic growth.
- Stress: 1,000-clip timeline; 50 connected lanes; rapid undo/redo; scrubbing at 60 Hz.
- macOS: the CI arm64 run is mandatory. The real-Mac checklist is in BUILD.md §5.
