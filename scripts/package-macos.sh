#!/usr/bin/env bash
# Builds a self-contained Vela.app and a .dmg from a macOS build directory.
# The app is ad-hoc signed (runs locally / on test Macs after removing quarantine).
# Developer ID signing + notarization require Apple credentials (see BUILD.md).
set -euo pipefail

BUILD_DIR="${1:?usage: package-macos.sh <build-dir>}"
DIST="$BUILD_DIR/dist"
SRC_APP="$BUILD_DIR/bin/Vela.app"
VERSION="$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$SRC_APP/Contents/Info.plist")"

rm -rf "$DIST"
mkdir -p "$DIST"
cp -R "$SRC_APP" "$DIST/"
APP="$DIST/Vela.app"

# Locate the vcpkg-installed FFmpeg dylibs so macdeployqt can bundle them.
VCPKG_LIB="$(find "$BUILD_DIR/vcpkg_installed" -maxdepth 2 -type d -name lib | head -n1)"
macdeployqt "$APP" -libpath="$VCPKG_LIB" -verbose=1

# Verify every bundled binary is arm64 and that no dylib still points outside the bundle.
fail=0
while IFS= read -r -d '' bin; do
    if file "$bin" | grep -q 'Mach-O'; then
        if ! lipo -archs "$bin" | grep -q arm64; then
            echo "not arm64: $bin"; fail=1
        fi
        if otool -L "$bin" | tail -n +2 | awk '{print $1}' | grep -E '^/(usr/local|opt/homebrew|Users|private)' ; then
            echo "external dependency in: $bin"; fail=1
        fi
    fi
done < <(find "$APP/Contents" -type f -print0)
[ "$fail" -eq 0 ] || { echo "bundle check failed"; exit 1; }

# Ad-hoc signature (required for arm64 code; NOT a distribution signature).
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

DMG="$DIST/Vela-$VERSION-arm64-unsigned.dmg"
hdiutil create -volname "Vela $VERSION" -srcfolder "$APP" -ov -format UDZO "$DMG"
echo "created $DMG"
