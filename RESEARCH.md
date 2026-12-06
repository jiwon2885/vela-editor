# RESEARCH.md — Benchmarking, reverse-engineering and technology research

Detailed reports (with sources and a separate tag for verified facts vs inference):

| Report | Content |
|---|---|
| `docs/research/fcp-behavior.md` | Final Cut Pro behavioral spec from Apple's public user guide and FCPXML DTD: magnetic timeline, connected clips, storylines, edit operations, trims, shortcuts, UI layout in words, FCPXML structure, **29 acceptance tests (§12)** and open questions (§13) |
| `docs/research/oss-and-licensing.md` | Architecture comparison of Kdenlive, Shotcut, Olive, OpenShot, Blender VSE, MLT, GES, OTIO, FFmpeg, whisper.cpp; license analysis (Qt, FFmpeg, MLT, codecs, AI); GitHub Actions runner facts; Qt+FFmpeg vs Qt+MLT recommendation |
| `docs/research/rea.md` | Evaluation of REA (Reverse Engineer Anything) |

## 1. Ground rules applied
- Final Cut Pro is **not installed**, and no binary or source is available. We analyze only public
  documentation, FCPXML specs and tutorials. We do not reconstruct FCP internals. Statements about
  FCP's internals are marked as inference.
- No Apple code, icons, images or UI assets are copied. Vela's visual design (colors, layout
  proportions, iconography) is independent. Behavior (workflows, edit semantics) follows public docs.

## 2. Key findings used in the implementation
1. **Magnetic timeline = gap-free ordered storyline + anchored children.** Empty time in the primary
   storyline is always an explicit gap clip. Implemented as `Sequence::primary` with derived positions
   (`src/core/Timeline.cpp`). [Documented behavior; implementation model is ours]
2. **Connected clips are pinned to a parent media frame.** FCPXML stores an anchored item's
   `offset` in the parent's local time: `T(child) = T(parent) + offset − parent.start`. We use the same
   representation, so trims, slips and splits move connected clips exactly as the FCPXML model implies.
   [Documented in FCPXML DTD]
3. **Ripple vs no-ripple split** (Append, Insert, Delete and Select-tool trims ripple; Overwrite,
   Replace-with-Gap, Roll, Slip and Slide don't). This is encoded in tests T1–T29.
4. **FCPXML time is rational seconds** (e.g. `1001/30000s`). Our integer tick clock (705,600,000/s)
   converts losslessly for all standard rates (`ticksToRationalSeconds`).
5. **Open behaviors decided by us** (FCP behavior undocumented, §13): slip moves connected clips with the
   parent's media (pinned-frame model); `` ` ``-delete re-parents to the clip under the child's anchor;
   a trailing empty gap is removed; the default gap length is 3 s.

## 3. Engine decision: Qt 6 + FFmpeg directly (custom engine), not MLT
Summary of `oss-and-licensing.md` §D, with our validation:
- MLT stores positions as int frames at one profile rate. Mixed-rate exact time and FCPXML mapping
  would need a second model on top (Kdenlive already does this).
- The useful MLT modules are GPL (qt6, plusgpl, vidstab, rubberband, Movit), which conflicts with the
  LGPL goal.
- MLT is not in vcpkg and is MSYS-oriented on Windows. FFmpeg has an official vcpkg port.
- Olive (custom engine on FFmpeg + Qt) shows the approach is viable. Shotcut and Kdenlive show the
  maintenance cost of MLT's model mismatch.
Validation evidence is in TASKS.md T0-3…T0-7 (frame-accurate decode, sample-accurate audio, export
verification).

## 4. REA (Reverse Engineer Anything) — evaluated, not installed
Facts (see `docs/research/rea.md`):
- It is an MIT TypeScript CLI/MCP server (`npx rea-agents setup`) that drives Ghidra, IDA, Hopper or Kuna
  to analyze **compiled** software, JS bundles, Android apps and network captures.
- Windows support is official, but its Ghidra path is labeled "experimental read-only" there. JS bundle
  recovery is Linux-only (issue #7742).
- It is not a sandbox: it runs with full user permissions. The project changes very quickly
  (~12.8k commits in 8 months), and its reported star count (491k) looks implausible.

Decision (2026-12-07): the user approved installing it "if the research checks out". It did **not**
fully check out, so it is **not installed** for now:
- **Low value.** Our analysis targets are open-source projects (read the source directly) and public
  docs/file formats (FCPXML has a DTD). REA has no FCPXML or MP4/MOV analysis feature. FCP itself is
  not available to analyze.
- **Security and supply-chain risk.** It runs unsandboxed, and installing `@latest` pulls from a project
  that changes very fast.
- **Revisit** if we need to inspect compiled artifacts, for example to compare our own macOS `.app`
  bundle layout or to analyze a binary plug-in format. Then: pin a version, use a separate Claude
  config dir, start with `--dry-run`.

## 5. GitHub Actions facts (from docs.github.com, see oss-and-licensing.md §C)
- `macos-15` / `macos-latest` are arm64 (M1, 3 cores, 7 GB). They are free for public repos.
  Private repos are billed about 10× Linux.
- Hosted macOS runners have no usable GPU/Metal. GUI tests must run offscreen, and GPU validation needs a
  real Mac.
- The vcpkg `x-gha` cache backend was removed, so we use the `files` provider with `actions/cache`.

## 6. Open research items
- Real FCP FCPXML exports to validate interchange (needs a Mac with FCP). Until then FCPXML
  compatibility is "spec-based, unverified".
- Hardware decode paths (D3D11VA / VideoToolbox) and their zero-copy interop with QRhi (Phase 1–2).
