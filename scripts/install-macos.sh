#!/usr/bin/env bash
# One-command install/update of Chan (codename Vela) on an Apple Silicon Mac (personal use, no Developer ID).
#
#   curl -fsSL https://raw.githubusercontent.com/jiwon2885/vela-editor/main/scripts/install-macos.sh | bash
#
# Files downloaded by curl carry no quarantine flag, so the ad-hoc signed app opens without the
# Gatekeeper "unidentified developer" block. Running it again installs the latest release.
#
# Environment (used by CI tests):
#   VELA_DMG=<path>      install from a local .dmg instead of downloading the latest release
#   VELA_APP_DIR=<dir>   install into <dir> instead of /Applications (or ~/Applications)
#   VELA_NO_OPEN=1       don't launch the app afterwards
set -euo pipefail

REPO="jiwon2885/vela-editor"

say() { printf '\033[1m==> %s\033[0m\n' "$*"; }
die() { printf '\033[31m오류: %s\033[0m\n' "$*" >&2; exit 1; }

main() {
    [ "$(uname -s)" = "Darwin" ] || die "macOS에서만 실행할 수 있습니다."
    [ "$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" = "1" ] || die "Apple Silicon(M1 이상) Mac이 필요합니다."
    local major
    major="$(sw_vers -productVersion | cut -d. -f1)"
    [ "$major" -ge 13 ] || die "macOS 13 이상이 필요합니다 (현재 $(sw_vers -productVersion))."

    local tmp
    tmp="$(mktemp -d)"
    trap 'hdiutil detach "'"$tmp"'/mnt" -quiet >/dev/null 2>&1 || true; rm -rf "'"$tmp"'"' EXIT

    local dmg
    if [ -n "${VELA_DMG:-}" ]; then
        dmg="$VELA_DMG"
        [ -f "$dmg" ] || die "$dmg 파일이 없습니다."
    else
        say "최신 버전을 다운로드하는 중…"
        dmg="$tmp/Vela.dmg"
        # Every release carries a fixed-name copy, so no GitHub API call (rate limited) is needed.
        if ! curl -fL --retry 3 --progress-bar -o "$dmg" \
                "https://github.com/$REPO/releases/latest/download/Chan-arm64.dmg"; then
            local url
            url="$(curl -fsSL "https://api.github.com/repos/$REPO/releases/latest" \
                | grep -o '"browser_download_url": *"[^"]*\.dmg"' | head -n1 | sed 's/.*"\(https[^"]*\)"/\1/')" || true
            [ -n "$url" ] || die "설치 파일을 받지 못했습니다. 인터넷 연결을 확인하고 다시 실행하세요."
            curl -fL --retry 3 --progress-bar -o "$dmg" "$url" || die "다운로드에 실패했습니다."
        fi
    fi

    local dest="${VELA_APP_DIR:-}"
    if [ -z "$dest" ]; then
        if [ -w /Applications ]; then dest=/Applications; else dest="$HOME/Applications"; fi
    fi
    mkdir -p "$dest"

    if [ -z "${VELA_APP_DIR:-}" ] && pgrep -xq Chan; then
        say "실행 중인 Chan을 종료합니다 (저장하지 않은 작업은 다음 실행 때 복구할 수 있습니다)…"
        osascript -e 'quit app "Chan"' >/dev/null 2>&1 || true
        for _ in 1 2 3 4 5 6 7 8 9 10; do pgrep -xq Chan || break; sleep 1; done
        pgrep -xq Chan && die "Chan이 종료되지 않았습니다. 직접 종료한 뒤 다시 실행하세요."
    fi

    say "설치하는 중…"
    mkdir -p "$tmp/mnt"
    hdiutil attach "$dmg" -nobrowse -readonly -noautoopen -quiet -mountpoint "$tmp/mnt" \
        || die "설치 파일을 열 수 없습니다."
    [ -d "$tmp/mnt/Chan.app" ] || die "설치 파일 안에 Chan.app이 없습니다."
    rm -rf "$dest/Chan.app.new"
    ditto "$tmp/mnt/Chan.app" "$dest/Chan.app.new"
    hdiutil detach "$tmp/mnt" -quiet || true
    rm -rf "$dest/Chan.app"
    mv "$dest/Chan.app.new" "$dest/Chan.app"
    xattr -dr com.apple.quarantine "$dest/Chan.app" 2>/dev/null || true
    # Before 0.1.2 the app was called Vela: remove that copy so only one remains.
    if [ -z "${VELA_APP_DIR:-}" ] && [ -d "$dest/Vela.app" ]; then
        osascript -e 'quit app "Vela"' >/dev/null 2>&1 || true
        rm -rf "$dest/Vela.app" && say "이전 이름의 앱(Vela.app)을 지웠습니다."
    fi
    codesign --verify --deep --strict "$dest/Chan.app" || die "설치된 앱의 서명 확인에 실패했습니다."

    local version
    version="$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$dest/Chan.app/Contents/Info.plist")"
    say "Chan $version 설치 완료: $dest/Chan.app"
    # /Applications was not writable, so the update went to ~/Applications: an older copy in
    # /Applications would still be the one Launchpad and Spotlight open.
    if [ "$dest" != /Applications ] && [ -z "${VELA_APP_DIR:-}" ] && [ -d /Applications/Chan.app ]; then
        printf '\033[33m주의: 이전 버전이 /Applications/Chan.app에 남아 있습니다 (쓰기 권한이 없어 %s에 설치했습니다).\n' "$dest"
        printf '      Launchpad/Spotlight가 이전 버전을 열 수 있으니 /Applications/Chan.app을 직접 삭제하세요.\033[0m\n'
    fi
    if [ -z "${VELA_NO_OPEN:-}" ]; then
        open "$dest/Chan.app"
        echo "Chan을 실행했습니다. 다음부터는 Launchpad나 응용 프로그램 폴더에서 여세요."
    fi
}

main "$@"
