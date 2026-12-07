# CHANGELOG

## [0.1.3] — 2026-12-07
### Added
- **View > Language**: Korean (한국어), English and Japanese (日本語). Menus, panels, dialogs, edit
  messages and effect names are translated using Final Cut Pro / Premiere Pro terminology; the first launch
  follows the system language. Keyboard shortcut customisations are kept across languages.
- **Color adjustment bar** (iMovie-style, View > Color Adjustments, Ctrl+6, or the palette button above the
  viewer): drag gradient sliders for brightness/contrast (one slider, three handles), saturation and colour
  temperature on the selected clips; live preview, one undo step per drag, double-click to reset, Reset All.
- Final Cut Pro editing tools: Cut / Copy / Paste (Cmd+V inserts at the playhead) / Paste as Connected
  Clip (Option+V); right-click clip menu; Enable/Disable Clip (V); box selection; volume line and audio
  fade handles on clips; trim/move feedback next to the pointer; Change Duration (Ctrl+D), Extend Edit to
  Playhead (Shift+X), Reveal in Browser (Shift+F).
- Viewer: on-screen Transform (Shift+T: drag to move, corners to scale) and a scrub bar with In/Out.
- Effects browser search; drag effects, transitions and titles onto the timeline.
- Inspector values change by dragging their labels (one undo step per drag).
- Timeline lanes scroll vertically when they do not fit; zoom slider in the timeline bar.
- `Chan --screenshot <file>` saves a picture of the main window (UI checks).

### Changed
- Timeline clips in Final Cut Pro style: filmstrip filling the clip, name label, audio band with the
  waveform rising from the bottom, yellow selection; timeline bar with the sequence name and duration
  in the middle, skimming/snapping and zoom on the right. Browser thumbnails show durations.
- Export sizes and presets follow the sequence's shape (a vertical short at 1080p is 1080×1920); a range
  selection can be exported on its own.
- Professional layout proportions (like Final Cut Pro): viewer, browser and inspector share the top ~55 %,
  the timeline gets ~45 %; panel title bars, a compact viewer bar (timecode | transport | duration), smaller
  type and controls, thin scroll bars. Saved panel sizes from older versions are reset once.

### Fixed
- HDR video (HLG/PQ, e.g. iPhone) no longer looks grey and washed out: it is tone mapped to SDR (B-039).
  Colour tags stored only in the container are honoured (B-040).
- Playback no longer lags for minutes after importing 4K/60p video: thumbnail work is lighter, runs at low
  priority and pauses while playing (B-041).
- Faster export (bit-identical output; 6-core PC, 4K60 to H.264): 8 s of HDR 26.3 s → 14.7 s, 4 s of SDR
  5.9 s → 5.0 s. Frames render and convert to the encoder format on two workers; a lone full-frame clip
  is used as is (no clear-and-copy); HDR tone mapping uses SIMD (SSE2 / NEON).
- The playback clock never runs ahead of the sound when audio stalls (start-up, underruns).
- 50/60 fps media no longer drops frames because of audio-clock jumps (B-042). Playback lowers its resolution
  automatically when frames cannot be rendered in time and returns to full quality when paused.

## [0.1.2] — 2026-12-07
### Changed
- The app is now called **Chan** (Chan.app / Chan.exe, window title, About, file dialogs) with a new
  icon (macOS .icns, Windows .ico, window icon). Settings, models and autosave now live under
  `Chan/Chan` in the app data folder. The installer removes an old `Vela.app` from the same folder.
  Internals (namespace, `vela-cli`, `.vela` project files) keep the Vela name.

## [0.1.1] — 2026-12-07

### Fixed — release 0.1.1 (review 3 of 0bfd4f5: BUGS.md B-031 … B-038)
- FCPXML: multicam angles with several recordings no longer make the imported multicam too short; mc-clips that
  use a later recording stay valid and in place (that recording plays black/silent, with a warning: Vela keeps
  one recording per angle). An mc-clip past its multicam is shortened with a warning (B-031).
- Angle Viewer: thumbnails keep updating during playback with many or large angles (a set is always finished,
  each angle shows as soon as it is decoded, ≤ 15 requests/s while playing) (B-032); closing it releases every
  decoder (B-033).
- Live angle cuts while playing land on the frame on screen (they could be a frame late, or fail on a clip's last
  frame) (B-034).
- Start-timecode sync works for media imported by older builds (the timecode is read from the file) (B-035) and
  across midnight (B-038); cancelling audio sync never creates the multicam clip (B-037); relink ignores multicam
  definitions no clip uses any more (B-036).
- `install-macos.sh`: warns when the update went to ~/Applications while an older /Applications/Vela.app remains.

### Performance — release 0.1.1 (PERFORMANCE.md, "Release 0.1.1 pass")
- Preserve Pitch: a pitch-preserved clip reuses the audio decoder of the previous clip of the same file instead
  of opening the file again (same samples; the codec is reset): a timeline of 60 retimed clips mixes 5.5x faster
  (13x → 72x realtime), 2x shuttle on it 4.7x and 8x shuttle 11x faster (1.8x → 20x realtime, it was close to
  underrunning).
- The renderer seeks an idle decoder instead of opening another one when it cuts back to a file (multicam angles,
  A/B edits, many cuts from one recording): less memory (4-angle 1080p multicam 509 → 399 MB private, with the
  Angle Viewer on 4K angles 2.1 → 1.3 GB); pictures identical.
- Shuttle above 1x renders at most 60 frames per second (what the display can show): 8x uses 29 % less CPU and no
  longer counts ~100 "dropped" frames per second.
- Angle Viewer thumbnails use hardware decoding where available (like playback), 2 decoder threads each: with
  4 × 1080p angles during playback the app uses 103 % instead of 191 % of a core.
- Benchmarks: `vela-cli new-multicam`, a retimed scenario in `bench --save-scenarios`, project checksums and
  transport rates in `bench <project.vela>`, `Vela --bench-playback … --rate R --angle-viewer`.

### Added — Pitch-preserving retime and audible shuttle (T2-PITCH)
- **Preserve Pitch** (on by default, like Final Cut Pro): retimed clips (constant speed and every speed-ramp
  segment) now keep the pitch of their audio — 200 % no longer sounds like a chipmunk, 50 % no longer sounds
  deep. Own WSOLA time-stretcher (`media/TimeStretch.h`: 21 ms Hann frames, 8 ms similarity search, channels
  spliced together, zero content latency, bounded position error, output independent of chunk sizes); no new
  library. Holds stay silent; reverse clips are still resampled.
- Inspector > Speed: **Preserve Pitch** checkbox; Clip > Retime > **Preserve Pitch** (checkable). Both are
  undoable. Turning it off gives the previous tape-like resampling.
- **J/K/L shuttle is audible:** 2x and 4x (and any rate up to 4x) play the timeline time-stretched at normal
  pitch; 8x–32x play short pitch-correct grains from the current position; reverse (J) plays the audio
  backwards (exactly at 1x) and reversed grains when faster. The picture stays in sync with what is heard
  (clock = play start + rate × heard audio time); the level meters follow the audio at every speed.
- `vela-cli bench … --only audio` reports retimed (Preserve Pitch vs resampled) and shuttle realtime factors.

### Changed
- Project format 5 is written only when a clip has Preserve Pitch turned off; every older project opens with
  it on, so retimed clips in existing projects now play at their original pitch (turn it off per clip to get
  the old sound).

### Added — Interface motion (T2-MOTION)
- Timeline motion: after any edit (delete, insert, append, trim, blade, undo/redo, speed change, drags of
  neighbours) clips glide from where they were painted to their new place (ease-out cubic, 190 ms); inserted
  clips fade in, deleted clips fade out where they were; a new edit during a glide retargets from the painted
  position. The model, hit-testing, snapping, selection and keyboard edits always use the final layout; only
  painting interpolates (offsets per clip id that decay to zero). Trim/roll/slip/slide drags stay 1:1 with the
  pointer; a blade (and its undo) changes clips in place.
- Smooth zoom (Zoom In/Out, Zoom to Fit, Ctrl+wheel notches) around the playhead or mouse position; mouse-wheel
  steps glide (130 ms); trackpads scroll 1:1 with pixel deltas and the OS momentum (no extra smoothing); macOS
  pinch zoom (`QNativeGestureEvent`), two-finger double tap = Zoom to Fit. Playback follow turns pages smoothly.
- Hover highlight, selection outline and the snap guide fade (100–120 ms); dragging media over the storyline
  opens a gap for it (up to 40 % of the view) that the drop fills.
- View > Interface Animations (persisted, default on). macOS: also off while System Settings > Accessibility >
  Display > Reduce motion is on (`Motion_mac.mm`). Always instant in automation (offscreen platform,
  `--smoke-test`, `--bench-*`), so existing tests and benchmarks are unchanged.
- `src/app/Motion.h/.cpp`: shared durations, easing, injectable clock, global switch, a frame ticker that runs at
  the screen's refresh rate only while something animates. `Vela --bench-edits` reports an `animated` section.

### Changed
- During playback the timeline repaints only the strips under the old and new playhead (timeline paint per
  frame 1.09 → 0.43 ms, PERFORMANCE.md).
- Ctrl+wheel zoom scales with the wheel delta (one notch = ×1.25 as before; high-resolution steps zoom less).

## [0.1.0] — 2026-12-07
First complete build for personal use: Development Complete + macOS Build Complete (FINAL_REPORT.md).
245 tests green three consecutive times locally and on CI run 47761217133 (Windows x64, macOS arm64).
Deferred: AI background removal. Not yet run on a real Mac.

### Added — Multicam, speed ramps, translated captions
- Multicam clips (T2-MULTICAM): Clip > New Multicam Clip… builds a multicam definition from the clips selected
  in the browser (one angle per clip, up to 16) synchronised by **audio** (decoded at 4 kHz mono, mean-removed,
  normalised cross-correlation from one zero-padded FFT, best lag within ±60 s over the first 3 min),
  **start timecode** (new `MediaInfo::timecode`, read from the file; SMPTE NDF/DF parser `parseTimecode`) or
  **clip start**, and inserts a multicam clip at the playhead. Keys 1–9 cut and switch to an angle at the
  playhead, Alt+1–9 switch the whole clip; View > Angle Viewer (Ctrl+Shift+7) shows every angle at low
  resolution on a worker thread (click = cut, Alt-click = switch, 1–9, mode: video and audio / video only /
  audio only). Inspector Multicam section (video and audio angle). Renderer: the active video angle at
  multicam time minus its sync offset; mixer: the audio angle's sound. FCPXML: `<media><multicam><mc-angle>`
  resources and `<mc-clip>` with `<mc-source srcEnable>` exported and imported (was: gaps with a warning).
  API: `Multicam`, `MulticamAngle`, `Project::multicams`, `buildMulticam`, `Timeline::createMulticam /
  switchAngle / cutAndSwitchAngle`, `vela/media/Sync.h` (`estimateLag`, `syncByAudio`, `syncByTimecode`).
- Speed ramps (T2-RAMPS): `Clip::speedRamp` (constant-speed segments, 0 % = hold); media time is the integral
  of the speed (exact integer arithmetic). Clip > Retime > Blade Speed (Shift+B), Speed Ramp to 0 % / 50 % /
  200 %; Inspector Speed section Constant/Ramp mode with one speed per segment and Add Segment at Playhead.
  Changing a segment's speed keeps its media and ripples like Retime. Renderer, mixer (per-sample media
  position, holds silent), scene detection and the project format follow the ramp.
- Translated captions (T3-TRANSLATE): "Translate to English" in the AI panel and AI > Add English Captions
  (Translate Speech) use whisper's translate task; captions are tagged with their language
  (`Caption [en]: …`) and File > Export Captions (SRT) asks which language to export when there are several.
### Changed
- Project format version 4 (written only when a project has multicam clips or speed ramps; others stay 2/3).
- `TestPattern` can generate delayed noise audio (`audioNoiseSeed`, `audioDelaySamples`) and a start timecode
  (`timecode`, `.mov`); `WriterParams::timecode`.
- `Transcript` reports `spokenLanguage` and `translated`; `language` is the language of the text.
### Fixed
- B-029: a reversed clip showed the frame after its media range on its first frame. It now shows the range's
  last frame first and its first frame last (`Clip::displayTime`).
### Added — Phase 2 curves, stabilization, title animation, plug-ins
- Color Curves effect (`curves`): master + red/green/blue monotone cubic (Fritsch–Carlson / PCHIP) curves in
  `Effect::data` (compact JSON), applied through 256-entry tables, `mix` parameter. Inspector curve editor
  (`app/CurveEditor`): channel selector, drag points (live preview, one undo step per drag), double-click to
  add, right-click or Delete to remove, Reset. API: `CurveSet`, `parseCurves`, `curvesToJson`, `evalCurve`.
- Hue/Saturation (hue range) effect (`hue-sat`): HSL secondary with hue centre, range, softness, hue shift,
  saturation and lightness (all animatable).
- Stabilization effect (`stabilize`) with an Inspector **Analyze** button (background job, progress, cancel,
  one undo step) and analysis status. Own phase-correlation motion estimation (translation + rotation),
  Gaussian path smoothing (Smoothness), Auto Zoom to hide borders, Extra Zoom, rotation correction; data
  indexed by media time (retime-safe), identity outside the analysed range. `vela/media/Stabilize.h`;
  effects now receive the media time (`applyEffects(..., mediaTime)`).
- Title animations: in/out presets None, Fade, Slide Up, Slide Left, Scale, Typewriter with durations
  (`TitleSettings::animIn/animOut/...Duration`, project keys written only when used; Inspector Title
  section). The title rasterizer takes a visible-character count (typewriter, deterministic, full-text
  layout). FCPXML export writes animated titles static with a warning.
- Video effect plug-ins: stable C ABI (`vela/media/PluginApi.h`, version 1) and loader
  (`vela/media/Plugins.h`); loaded at startup from `plugins/` next to the executable and in the app data
  folder (CLI: also `VELA_PLUGIN_PATH`); registered as `plugin:<id>` in the Effects browser and Inspector.
  Example plug-in `examples/plugins/invert` (CMake option `VELA_BUILD_EXAMPLE_PLUGINS`, ON). Missing
  plug-ins: the project opens, the effect is kept and rendered as no-op, with a status-bar/stderr warning.
  Documentation: `docs/plugins.md`.
### Changed
- `TitleRasterizer` gained a `visibleChars` argument (`-1` = all). MSVC flags `/permissive-` and
  `/Zc:__cplusplus` now apply to C++ only (the example plug-in is C).
### Added — Phase 2 proxies, render queue and preferences
- Proxy media (`vela/media/Proxy.h`, `app/ProxyManager`): Create/Remove Proxy Media (File menu and browser
  context menu) for selected clips, written in the background (one worker, progress and cancel in the status
  bar) to `<project>.vela-proxies` or the app cache. Half resolution, video only, `.mov`; ProRes 422 Proxy on
  macOS, else H.264 via the platform encoder, else MPEG-4 Part 2. Frame rate, frame count and timestamps equal
  the original's (frame-identical edits). `Asset::proxyPath` saved (+ relative path); relinking drops it.
- Preview Media: Original / Proxy (View menu and viewer combo); the playback renderer decodes video from
  proxies where they open, falls back to originals otherwise; audio and export always use the originals.
  New `VideoCodec::ProRes422Proxy`, `WriterParams::keyframeInterval`, `FrameRenderer::setUseProxies`.
- Render queue: Export dialog "Add to Queue"; jobs render a snapshot of the timeline taken when queued, one at a
  time on a worker thread while editing continues; Render Queue window (status, progress, ETA, cancel,
  remove, reveal output, clear finished; View > Render Queue, Ctrl+9); status-bar progress; quitting with
  unfinished jobs asks to wait or cancel.
- Customize Shortcuts (Edit menu, Ctrl+Alt+K): all menu commands with search, key editor, conflict refusal or
  swap, reset (one/all), persistence in QSettings, JSON preset export/import.
- Workspaces (View > Workspaces): Default, Color, Audio and saved user layouts; View > Browser, Inspector
  (Ctrl+4) and Audio Meters toggles.
- User presets: export presets (Save/Delete Preset in the Export dialog) and effect presets (Effects browser
  "Save Preset…" and a "Presets" category; keyframes re-based on the target clip). `effectChainToJson` /
  `effectChainFromJson` in `ProjectIO.h`.
### Added — Phase 2 compound clips and compositing
- Compound clips (FCP semantics): project-level shared definitions (`Project::compounds`), `ClipKind::Compound`
  instances in compound time, trimmable/slippable/connectable with the contents as media limits. New Compound
  Clip (Alt+G) from a contiguous storyline range or from connected clips; Break Apart Clip Items
  (Ctrl+Shift+G) now handles storylines and compound clips (a trimmed compound breaks apart into its visible
  part); Reference New Parent Clip; Open Compound Clip / double-click, Back to Parent Timeline (Ctrl+[) with
  a breadcrumb and Back button in the timeline toolbar. Edits inside have their own undo history and change
  every instance; instances follow their contents' length. Recursion guard (also on load).
- Renderer and mixer render compound clips recursively (contents on a transparent canvas, then the clip's own
  effects, transform and blend; inner audio mixed, then the clip's volume/fades/effects), depth limit 16.
- Blend modes per clip (Normal, Multiply, Screen, Overlay, Add, Darken, Lighten, Difference, Soft Light):
  Inspector "Blend mode" in the Video section; compositing is now straight-alpha correct on transparent
  backdrops (unchanged, bit-identical results over opaque backdrops in Normal mode).
- Shape masks: "Shape Mask (Rectangle)" and "Shape Mask (Ellipse)" video effects (category Masks): centre,
  size, rotation, feather, invert, all animatable.
- Project format 3 (written only when a project has compound clips; version-2 files still load and projects
  without compounds are still written as version 2). Clip settings key `blend` (absent = normal).
- FCPXML: compound definitions are exported as `<media><sequence>` resources used by `<ref-clip>`, and imported
  back (FCP `tcStart` of the compound mapped to compound time); multicam is still imported as gaps with a
  warning. Blend modes are not exchanged (the DTD leaves `adjust-blend mode` values undefined): warning.
### Added — Phase 2 audio
- Per-clip audio effects (`Clip::audioEffects`, project key `audioEffects`; older version-2 files load with
  none): 3-band parametric EQ, high-pass, low-pass, compressor, limiter, spectral-gating noise reduction
  (adaptive noise estimate, latency compensated), gain, pan. Animatable parameters; applied after
  decode/retime and before volume, fades and crossfades in `AudioMixer`, so preview and export match.
  Stateful processing is chunk-size independent; seeks prime the effect state from preceding clip audio.
- Inspector "Audio Effects" section (add menu, enable, reorder, remove, parameter rows with keyframes) and an
  "Add Effect" menu in the video Effects section; Effects browser "Audio" category.
- Master bus limiter at −1 dBFS (Sequence Settings, on by default, undoable) before the final hard clip.
- Stereo level meter next to the viewer (peak + 300 ms RMS, −60..0 dBFS, peak hold, latching clip
  indicator), synchronised with the audio clock; also works without an audio device.
- Through edits require equal audio effects; Detach Audio moves the audio effects to the audio clip.

## Phase 0
### Added
- Exact integer time base (705,600,000 ticks/s) with 128-bit mul/div and timecode/FCPXML rational formatting.
- Magnetic timeline engine: primary storyline, gaps, connected clips pinned to parent media (FCPXML model),
  append/insert/overwrite/connect, blade/blade all/blade clip, ripple delete, replace with gap,
  delete keeping connected clips, range delete, join through edit, ripple trims, roll, slip, slide,
  reorder, connected moves with lane collision avoidance, duplicate, markers, snapshot undo/redo.
- Versioned JSON project format with atomic save, relative media relinking and offline detection.
- FFmpeg (LGPL) media layer: probe, frame-accurate video decode, sample-accurate audio decode,
  CPU compositor (lane order, scale/position/opacity), audio mixer (gain), export with platform encoder
  selection, progress/cancel and deletion of partial files.
- Frame-coded test media generator and readers for automated output verification.
- `vela-cli`: version, probe, encoders, gen-test, new-project, export, verify, render-frame.
- Qt desktop app: media browser (thumbnails, search, sort, drag), viewer with transport and preview
  quality, timeline (select/trim/blade tools, ripple/roll/slip/slide, snapping, zoom, drag and drop,
  markers), inspector (opacity, scale, position, volume, enable), export dialog (only usable encoders,
  ETA, cancel), sequence settings, autosave and crash recovery, keyboard shortcuts.
- CI for Windows x64 and macOS arm64 with tests, smoke tests, .app/.dmg packaging.
- Harness documentation set.
