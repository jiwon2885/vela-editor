# PRD.md — Vela product requirements

## Vision
A fast, stable, professional desktop video editor with a magnetic-timeline workflow. It ships for
macOS (Apple Silicon first) and is developed and also runnable on Windows. It is a general-purpose tool,
not specific to any industry.

## Users
Editors who cut interviews, YouTube or corporate videos, short films and social content. They are
keyboard-centric and expect frame-accurate edits, real-time preview and reliable export.

## Principles
1. Edits are non-destructive. Source media is never modified.
2. Frame-exact: integer time and no drift. Preview equals export.
3. Never lose work: atomic saves, autosave, crash recovery.
4. Honest UI: every enabled control works. Unsupported features are hidden or disabled.
5. Responsive: decode, render, export and AI never block the UI thread.
6. Privacy: AI runs on-device by default. No media leaves the machine without explicit consent.

## Functional requirements by phase
Priorities: **P0** = Phase 0 (validation), **P1** = Phase 1 (core editor), **P2** = Phase 2 (pro),
**P3** = Phase 3 (AI). Status is tracked in TASKS.md, not here.

### Media management
| Req | Priority |
|---|---|
| Import video, audio and still images (dialog, drag and drop onto the window) | P0 |
| Media info (resolution, frame rate, codec, duration, audio format, VFR flag) | P0 |
| Media browser with thumbnails, search, sort | P1 (basic in P0) |
| Detect offline media; relink manually; auto-relink relative to the project | P1 (auto in P0) |
| Proxy generation and use | P2 |

### Timeline (magnetic)
| Req | Priority |
|---|---|
| Primary storyline, gap clips, connected clips with lanes | P0 (engine), P1 (full UI) |
| Append / Insert / Connect / Overwrite (E/W/Q/D) | P0 |
| Blade, Blade All, Delete (ripple), Replace with Gap, range delete | P0 |
| Ripple trim, Roll, Slip, Slide, Trim to playhead | P0 (engine and UI) |
| Move clips (reorder in primary; move or re-anchor connected) | P0 |
| Snapping, zoom, scroll, multi-select, markers | P0 basic, P1 complete |
| Undo/redo for every edit | P0 |
| Range selection (I/O), 3-point editing, source In/Out in browser | P1 |
| Connected storylines, compound clips, auditions | P1/P2 |
| Expanded audio / split edits (J/L cuts), audio roles | P1 |
| Skimming, J/K/L shuttle incl. reverse and speed steps | P1 |
| Keyboard shortcut customization | P2 |

### Viewer and playback
| Req | Priority |
|---|---|
| Play/pause, frame step, jump to edits, start/end | P0 |
| Real-time playback 1080p30 with A/V sync, frame dropping when late | P0 (verify), P1 (optimize) |
| Preview resolution (Full / Half / Quarter) | P0 |
| Hardware decoding | P1 |
| Full-screen viewer, playback speed | P1 |

### Project
| Req | Priority |
|---|---|
| New / Open / Save / Save As, versioned format | P0 |
| Atomic saves | P0 |
| Autosave + crash recovery | P0 (basic), P1 (backups/versions) |
| Sequence settings (resolution, frame rate) | P0 |
| Multiple sequences, libraries/events | P2 |

### Export
| Req | Priority |
|---|---|
| H.264 / HEVC (platform encoders), ProRes 422/HQ, MPEG-4 fallback | P0 (pipeline), P1 (all verified) |
| MP4 / MOV containers, resolution presets, bitrate, audio quality | P0 |
| Progress, ETA, cancel, deletion of partial files | P0 |
| Render queue, background export | P2 |

### Effects, color, audio, text (Phase 2)
Transitions; transform/crop/opacity/blend modes; keyframes; speed/reverse/freeze; color controls
(exposure, contrast, saturation, temperature, wheels, curves, LUT); scopes (histogram, waveform,
vectorscope); titles and subtitles (SRT import/export); audio volume/fades/EQ/noise reduction/meters;
FCPXML import/export; plug-in structure.

### AI (Phase 3)
Speech-to-text captions (whisper.cpp), silence detection and removal, scene detection, auto cut, highlight
extraction, horizontal-to-vertical reframing with subject tracking, background removal, loudness
normalization, natural-language edit commands. All results are normal, undoable edits.

## Non-functional targets (initial; see PERFORMANCE.md for measurements)
- Cold start under 3 s; idle memory with an empty project under 500 MB.
- 1080p30 single-stream real-time playback. 4K via hardware decode or proxies.
- Timeline interactions respond in under 100 ms.
- No crashes and no monotonic memory growth over long edit and export sessions.
