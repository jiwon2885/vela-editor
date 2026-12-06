# REA — Reverse Engineer Anything (morluto/rea): Research Notes

Researched: 2026-12-07. Nothing was installed. All facts come from web fetches of the repo, GitHub API, and third-party pages, listed under each section.
Legend: **[Verified]** = read directly from the repo, its docs, or the GitHub API. **[Inference]** = my own reasoning or extrapolation.

Caveat on method: most pages were read through a summarizing fetch tool, not as raw text. Command strings and quoted sentences are as returned. Before running anything, re-check them against the live docs.

---

## 0. Does the repo exist?

**[Verified]** Yes. https://github.com/morluto/rea is public, not archived, and under active development.
GitHub API (https://api.github.com/repos/morluto/rea) shows:

| Field | Value |
|---|---|
| Description | "Reverse engineer anything, Reimagine everything. RE anything from app behavior down to native binaries." |
| Created | 2026-04-14 |
| Last push | 2026-12-06 (the day before this research) |
| Stars / forks / watchers | 491,139 / 118,567 / 1,824 |
| open_issues_count (issues + PRs) | 1,276. The repo page showed about 650 issues and 626 PRs. |
| License | MIT |
| Language | TypeScript |
| Homepage | https://rea.tools |
| Topics | agent-skills, ai, android, claude-code, cli, mcp, security, ... |
| npm package | `rea-agents` |

The latest commits (https://api.github.com/repos/morluto/rea/commits) are 5 refactor and test commits from 2026-12-06, PR numbers around #17,5xx. The repo page reports about 12,771 commits in total.

**[Inference]** 491k stars and 118k forks in about 8 months is extremely unusual. Another source cited "265k+ stars" in October 2026 (https://www.dsebastien.net/rea-reverse-engineer-anything/), so the count is growing fast. I can't verify whether those stars are organic. Don't read popularity as a sign of quality or safety.

## 1. What it is and how it works

**[Verified]**
- REA is an **MCP server plus a CLI**, written in TypeScript and shipped on npm as `rea-agents` (README; https://www.dsebastien.net/rea-reverse-engineer-anything/). A coding agent (Claude Code, Codex, Cursor, and others) calls REA over MCP to inspect a target. REA returns findings with "evidence" (pseudocode, references, limitations).
- Its stated purpose: "See a feature you like. Understand how it works, down to the binary level." The README examples include tracing Notion's clipboard behaviour and changing the Chrome dino game's speed.
- **Targets** (from https://github.com/morluto/rea/blob/main/docs/reference/supported-targets.md):
  - Static, no external tools needed: .NET assemblies, APK signatures, PyInstaller, Deno compile, Go/Rust/UniFFI binaries, archives (tar, ar, Godot PCK, ...), ROM headers, ELF/DWARF, NuGet, VS Code extensions, OCI layouts. Media headers are covered only for game and asset formats: DDS, GLB, KTX, Ogg Opus, RIFF/XMA2, Bink 2.
  - Native decompilation needs one provider: **Hopper, Ghidra (12.2+), IDA, or Kuna**. objdump or Rizin can be used for offline inspection.
  - Optional external tools: WABT, YARA, pwntools, Apktool, JADX+JDK, adb, JEB, Binwalk/Unblob, TShark, sigrok-cli. A GDB/Rizin/Cutter bridge is also available (https://github.com/morluto/rea/blob/main/docs/reverse-engineering-tools.md).
  - Runtime capture: JS/Electron apps, websites (through a Chrome-family browser), Android through adb, process observation (Linux/macOS PTY only), and network captures (HAR, Fiddler SAZ, mitmproxy).
- **JavaScript/Electron workflows**: tools include `analyze_javascript_application`, `trace_application_feature`, `trace_javascript_semantics`, `compare_application_versions`, `compare_source_to_bundle`, and `compare_javascript_export_shapes`. They accept local directories, ASAR files, or JSON evidence bundles. The graph and compare tools "do not ... execute application code" (https://github.com/morluto/rea/blob/main/docs/guides/javascript/javascript-application-workflows.md).
- **Main MCP tools** (https://github.com/morluto/rea/blob/main/docs/reference/mcp-contracts.md): `inspect_artifact`, `inspect_binary_layout`, `analyze_function`, `list/search_procedures`, `list/search_strings`, `list/search_names`, `compare_functions`, `compare_artifacts`, `compare_application_versions`, `trace_call_path`, `get_call_graph`, `find_changed_behavior`, `get_evidence_bundle`, `inspect_analysis_view`, and others.
- **LLM use**: REA does not call an LLM itself. The host agent (for example Claude Code) does the reasoning. REA drives the decompilers and analyzers (reverse-engineering-tools.md; dsebastien article).

## 2. Installation, Windows 11, and Claude Code

### Exact commands
Sources: README at https://github.com/morluto/rea and https://github.com/morluto/rea/blob/main/docs/getting-started/installation.md.

```bash
# Standard (interactive: pick agents, preview the changes, approve; existing configs are backed up)
npx rea-agents setup
# README recommends this for updates (and the install doc uses it for setup too)
npx rea-agents@latest setup

# One-off inspection with no MCP registration
npx rea-agents@latest inspect-artifact /path/to/file.zip --json

# From source
git clone https://github.com/morluto/rea.git
cd rea && npm ci && npm run build:cached
npm link

# Claude Code only, profile-scoped (bash syntax as documented)
CLAUDE_CONFIG_DIR=~/.claude-rea npx rea-agents setup --client claude_code

# Manual Claude Code MCP registration
claude mcp add --scope local rea -- "/path/to/node" "/path/to/rea/scripts/rea.mjs" mcp

# Maintenance
rea doctor --json
rea update
rea uninstall            # add --purge-data to also delete cache/state
```

Setup flags: `--dry-run`, `--yes`, `--json`, `--client <name>`.

### Prerequisites [Verified]
- **Node.js 22.x (>=22.23.4), 24.x (>=24.22.1), or 26.12.1+**, plus npm. On Node 22, SQLite analysis is unavailable (supported-targets.md).
- Supported OS: Linux, macOS, or Windows x64 (installation.md).
- For native decompilation you need a provider: Ghidra 12.2+ with a 64-bit JDK (`JAVA_HOME`), or a licensed IDA, Hopper, or JEB. REA ships "no commercial-tool license, key, or activation entitlement" (https://github.com/morluto/rea/blob/main/DISCLAIMER.md).

### Claude Code integration [Verified]
For Claude Code, setup writes:
- an **MCP server entry** in `~/.claude.json` (or `$CLAUDE_CONFIG_DIR/.claude.json`)
- a **bundled skill** at `~/.claude/skills/reverse-engineer-anything`

Claude Code gets both an MCP server and a Skill. Setup supports more than 50 clients, Claude Code among them.

### Windows 11 [Verified + Inference]
- **[Verified]** Windows x64 is a supported platform for the core tool. The Windows Ghidra provider is described as **"Experimental read-only"** (https://github.com/morluto/rea/blob/main/docs/providers/windows-ghidra-p0.md):
  - It provides 27 read-only operations on PE/DLL files (x86, x64, ARM64) and DOS MZ.
  - Database edits are unavailable: annotation and renaming return `capability_unavailable`. Managed PE/CLI inspection is not supported on Windows.
  - Required environment variables (PowerShell):
    ```powershell
    $env:GHIDRA_INSTALL_DIR = "C:\tools\ghidra_12.2_PUBLIC"
    $env:JAVA_HOME = "C:\tools\jdk-25"
    $env:REA_ANALYSIS_PROVIDER = "ghidra"
    ```
- **[Verified]** `recover_javascript_sources` (JS bundle unbundling through Wakaru) works on **Linux x64 only**. It depends on util-linux `prlimit`. A Windows port is proposed in open issue https://github.com/morluto/rea/issues/7742.
- **[Verified]** Process observation over a PTY is Linux/macOS only (supported-targets.md).
- **[Verified]** 205 open issues mention Windows, including recent Windows Ghidra bugs (#16790, #16788, #16995) (GitHub issue search API).
- **[Inference]** Hopper is a macOS/Linux product, so on Windows the realistic free provider is Ghidra plus a JDK. Install plus Claude Code MCP registration on Windows 11 looks **feasible**. Expect the Windows experience to lag Linux/macOS. WSL2 would be needed for the Linux-only features.
- **[Inference]** The documented `CLAUDE_CONFIG_DIR=... npx ...` line is bash syntax. In PowerShell, set `$env:CLAUDE_CONFIG_DIR` first. The project folder path here contains Korean characters (`E:\파이널 컷`). I did not find any documentation about non-ASCII path handling. Test with `rea doctor --json` before relying on it.

## 3. License, restrictions, maintenance

- **[Verified] License: MIT**, "Copyright (c) 2026 morluto" (https://github.com/morluto/rea/blob/main/LICENSE). Third-party material keeps its own licenses (THIRD_PARTY_NOTICES.md).
- **[Verified] Usage policy** (DISCLAIMER.md, README):
  - Stated purpose: "lawful research, education, interoperability, software preservation, and analysis of software you own or are authorized to examine."
  - The project explicitly **does not support** "circumventing DRM, license checks, anti-cheat ...", "bypassing authentication ...", or "copying proprietary software or reproducing its protected code and assets."
  - The user is responsible for establishing legal authority over each target.
- **[Verified] Maintenance**: very active. Pushed 2026-12-06, about 12.8k commits, roughly 650 open issues and 626 open PRs, PR numbers above 17,500.
- **[Inference]** The issue and PR volume and the commit cadence look heavily automated or agent-driven. Expect frequent breaking changes; the project itself recommends always running `@latest`.

## 4. Usefulness for building an FCP-inspired video editor (no FCP binary)

**Bottom line [Inference]:** REA is a tool for binaries and shipped artifacts. It is **not** a source-repo analysis tool. For most of what this project needs, Claude Code reading source directly is simpler and better.

| Use case | REA value | Notes |
|---|---|---|
| Read open-source editor source (Kdenlive, Shotcut, Olive, OpenShot, MLT, OpenTimelineIO) | **Low** | The docs I reviewed list no source-repo or git-repo analysis tools (reverse-engineering-tools.md, mcp-contracts.md). These projects publish their source, so clone and read it. Respect their licences: Kdenlive, Shotcut, MLT, and OpenShot are GPL-family, OpenTimelineIO is Apache-2.0. Copying GPL code would impose GPL on our editor. |
| Analyze *installed binaries* of those editors | Low | It's legal (open source), but the source is a better reference than decompiled output. |
| FCPXML format | **None found** | The docs I reviewed list no XML or schema analysis tools. FCPXML is plain, Apple-documented XML: use Apple's DTD/docs and OpenTimelineIO's FCPXML adapter instead. |
| Media container analysis (MOV/MP4/ProRes) | None found | The documented media-header support covers game and asset formats only (DDS, GLB, KTX, Ogg Opus, RIFF/XMA2, Bink 2). Use ffprobe or MediaInfo instead. |
| **Our own build outputs** | **Moderate** | `inspect_artifact` and `inspect_binary_layout` on our installers, PE/DLL builds, or Electron ASAR. If we build on Electron or the web: `analyze_javascript_application`, `compare_application_versions`, and `compare_source_to_bundle` for checking bundle contents and diffing versions. `compare_artifacts` and `find_changed_behavior` help spot regressions between releases. Fully within the "software you own" policy. |
| Third-party proprietary editors (Premiere, Resolve, CapCut, ...) | **Avoid** | Their EULAs typically forbid reverse engineering. REA's own disclaimer forbids "reproducing its protected code." At most, observe public UI and behaviour without decompiling. |
| Web-based editors (browser observation) | Limited / caution | Runtime capture drives a Chrome-family browser and can make network requests. Use only on sites we own or are authorized to test. Learning UX patterns doesn't need RE tooling. |

## 5. Security concerns

**[Verified]** From https://github.com/morluto/rea/blob/main/SECURITY.md:
- "REA is not a general-purpose sandbox or a multi-tenant authorization service." Processes run "with the host process's permissions," meaning our Windows user account.
- "Runtime, debugger, instrumentation, browser, desktop and environment workflows can deliberately execute code, attach to processes, make network requests, write files or interact with applications." The recommendation is "an appropriately isolated account, VM or restricted environment" for hostile targets.
- Target content (binaries, web pages, captures) is treated as **untrusted**. The MCP contract docs say target content must never be executed as instructions, but prompt injection from analyzed content into the agent remains a risk inherent to the pattern **[Inference]**.
- Network: "Requested network operations, agent hosts and provider features such as IDA Free's cloud decompiler can communicate outside the host." Otherwise the README says analysis runs locally and targets are not uploaded. The security policy does not address telemetry.
- Tools that "execute," "capture," or "launch" require explicit caller approval. Static and desktop inspection "does not run the application" (mcp-contracts.md; https://github.com/morluto/rea/blob/main/docs/desktop-applications.md).
- Setup modifies `~/.claude.json` and `~/.claude/skills/`. It previews the changes, asks for approval, and writes backups (installation.md).

**[Inference] Additional risks:**
- `npx rea-agents@latest` runs whatever the newest npm release is, from a repo with very high churn and unusual star and fork numbers. That is a supply-chain risk. I could not fetch the npm and Socket.dev pages (HTTP 403), so I could not check install scripts or dependency alerts. Pin a version and run `--dry-run` first.
- The bundled skill and MCP server give the agent decompiler, debugger, and browser automation capabilities on the main workstation. Prefer a VM or a separate Windows user. Or use the profile-scoped `CLAUDE_CONFIG_DIR` setup so REA doesn't load in every Claude Code session.

## Sources
- https://github.com/morluto/rea (README)
- https://api.github.com/repos/morluto/rea and /commits
- https://github.com/morluto/rea/blob/main/docs/getting-started/installation.md
- https://github.com/morluto/rea/blob/main/docs/reference/supported-targets.md
- https://github.com/morluto/rea/blob/main/docs/reference/mcp-contracts.md
- https://github.com/morluto/rea/blob/main/docs/reverse-engineering-tools.md
- https://github.com/morluto/rea/blob/main/docs/desktop-applications.md
- https://github.com/morluto/rea/blob/main/docs/guides/javascript/javascript-application-workflows.md
- https://github.com/morluto/rea/blob/main/docs/providers/windows-ghidra-p0.md
- https://github.com/morluto/rea/blob/main/SECURITY.md
- https://github.com/morluto/rea/blob/main/DISCLAIMER.md
- https://github.com/morluto/rea/blob/main/LICENSE
- https://github.com/morluto/rea/issues/7742
- https://api.github.com/search/issues?q=repo:morluto/rea+windows+is:issue+is:open
- https://www.dsebastien.net/rea-reverse-engineer-anything/ (third-party article, Oct/Nov 2026)
- npm page https://www.npmjs.com/package/rea-agents and https://socket.dev/npm/package/rea-agents: both returned HTTP 403, not reviewed.
