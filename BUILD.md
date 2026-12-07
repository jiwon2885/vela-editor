# BUILD.md

## 1. Windows (development)

### Prerequisites (versions as installed 2026-12-07)
| Tool | Version | Install |
|---|---|---|
| Visual Studio 2022 Build Tools | 17.14 (MSVC, Windows 11 SDK 26100) | `winget install Microsoft.VisualStudio.2022.BuildTools` + VCTools workload |
| CMake | 4.4.3 | `winget install Kitware.CMake` |
| Ninja | 1.13 | `winget install Ninja-build.Ninja` |
| Qt | 6.10.3 msvc2022_64 + qtmultimedia | `pip install aqtinstall` → `aqt install-qt windows desktop 6.10.3 win64_msvc2022_64 -O E:\dev\Qt -m qtmultimedia` |
| vcpkg | commit `0e54c56a` (= `builtin-baseline`) | `git clone https://github.com/microsoft/vcpkg E:\dev\vcpkg` → `bootstrap-vcpkg.bat` |

### Non-ASCII path workaround
FFmpeg's configure (MSYS) breaks on non-ASCII paths, and the repo lives in `E:\파이널 컷`. So:
```
New-Item -ItemType Junction -Path E:\dev\vela-src -Target "E:\파이널 컷"
```
Build output and vcpkg packages go to `E:\dev\vela-build` (`scripts/dev.ps1` defaults).

### Build and test
```
./scripts/dev.ps1 build    # first run builds FFmpeg etc. via vcpkg (~20-40 min), later runs are cached
./scripts/dev.ps1 test
./scripts/dev.ps1 run
```
Outputs: `E:\dev\vela-build\windows-release\bin\Vela.exe`, `vela-cli.exe` (with Qt and FFmpeg DLLs deployed).

## 2. macOS arm64 (CI: `.github/workflows/ci.yml`)
```
brew install ninja pkg-config
export VCPKG_ROOT=<vcpkg checkout at the baseline commit>
cmake --preset macos-arm64 -DCMAKE_PREFIX_PATH=<Qt>/6.10.3/macos
cmake --build build/macos-arm64
ctest --preset macos-arm64
./scripts/package-macos.sh build/macos-arm64   # → build/macos-arm64/dist/Vela.app + Vela-<ver>-arm64-unsigned.dmg
```
Triplet `arm64-osx-dynamic` (FFmpeg as dylibs, required for LGPL relinking). Deployment target is macOS 13.0.

## 3. Signing and notarization (not yet possible)
CI produces an **ad-hoc signed, un-notarized** DMG. That is fine for internal testing:
right-click → Open, or `xattr -dr com.apple.quarantine Vela.app`. Public distribution needs:
1. An Apple Developer Program membership and a "Developer ID Application" certificate (the user must provide them).
2. `codesign --options runtime --timestamp --sign "Developer ID Application: …"` with entitlements
   (probably none beyond the defaults; no sandbox for now).
3. `xcrun notarytool submit … --wait`, then `xcrun stapler staple`.
The secrets would be stored as GitHub Actions secrets. This is not set up; it needs the user's account.

**Decision (2026-12-07): Vela is for the owner's personal use only, so Developer ID signing and
notarization are not needed.** The ad-hoc signed DMG is the deliverable.

**Install / update (one command):** open Terminal and paste
```
curl -fsSL https://raw.githubusercontent.com/jiwon2885/vela-editor/main/scripts/install-macos.sh | bash
```
`scripts/install-macos.sh` downloads the `.dmg` of the latest GitHub Release, copies `Vela.app` to
/Applications (or ~/Applications) and opens it. Files downloaded by curl carry no quarantine flag, so
there is no Gatekeeper block. Running it again updates to the newest release. CI tests the script on
every run (from the built .dmg) and, on `v*` tags, publishes the Release and installs from it.

Releases: push a tag `vX.Y.Z` (matching `project(VERSION)`); the macOS job attaches the .dmg.

Manual alternative: download the .dmg from the Releases page, drag `Vela.app` to Applications, open it
once, then System Settings → Privacy & Security → **Open Anyway**.

## 4. Release status ladder
| Status | Requirement |
|---|---|
| Development Complete | Required features done, and the Windows + common tests are green |
| macOS Build Complete | The CI arm64 build, tests, .app and .dmg are green |
| macOS Runtime Verified | The real-Mac checklist (§5) has been executed |
| Release Ready | Real-Mac stability and performance verified. (Signing/notarization: not applicable — personal use only) |

## 5. Real-Mac verification checklist (run on Apple Silicon hardware)
- [ ] Open the DMG, copy the app to Applications, first launch (Gatekeeper prompt for an unsigned build)
- [ ] Import H.264, HEVC, ProRes, iPhone HEVC (rotated, VFR) and 4K files
- [ ] Timeline edits (TEST_PLAN §4 steps 2–8) with trackpad scrolling, pinch zoom and Retina rendering
- [ ] Playback 1080p30 and 4K30: dropped frames, A/V sync, CPU/GPU in Activity Monitor
- [ ] Hardware decode/encode active (VideoToolbox) — export speed vs real time
- [ ] Export H.264/HEVC/ProRes; play in QuickTime Player
- [ ] Keyboard shortcuts with ⌘ mappings; menu bar integration
- [ ] 1-hour session: memory stable, no crash; thermals and battery noted
