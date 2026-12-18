#!/usr/bin/env bash
# No input monitoring, active desktop, external applications or personal pasteboard.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd -P)"
root="$repo/ui_host_darwin"
mkdir -p "$repo/target"
stage=$(mktemp -d "$repo/target/desktop-test.XXXXXX")
identifier="local.hirsel.desktop-fixture-$(uuidgen)"
cleanup() {
    /usr/bin/defaults delete "$identifier" 2>/dev/null || true
    rm -rf "$stage"
}
trap cleanup EXIT
flags=(-Wall -Werror -I"$stage")
case "${1:-}" in
    --sanitize)
        # Instrument the sources in the temporary build. Leave the pinned
        # release archives alone. objc_msgSend has many function types.
        flags+=(-O1 -g -fno-omit-frame-pointer "-fsanitize=address,undefined"
                -fno-sanitize=function -fno-sanitize-recover=all)
        python3 "$root/native/embed-metal.py" "$root/../shaders/uber.metal" >"$stage/uber_metal_src.h"
        ;;
    "") ;;
    *) echo "usage: $0 [--sanitize]" >&2; exit 2 ;;
esac
archives=()
for part in win gpu document folder auth video controls restore preferences images html maps viewer; do
    prefix="${part:0:1}"
    if [ "$part" = folder ]; then prefix=fo; fi
    if [ "$part" = viewer ]; then prefix="vi"; fi
    "${HIRSEL:-hirsel}" inspect "$root" --foreign-header "local/ui_host_darwin@0/${part}_native" > "$stage/hdar${prefix}_abi.h"
    if [ "${1:-}" = --sanitize ]; then
        xcrun clang "${flags[@]}" -std=c11 -fblocks -Wno-unterminated-string-initialization \
            -I"$root/native" -c "$root/native/darwin_$part.c" -o "$stage/$part.o"
        archives+=("$stage/$part.o")
    else
        archives+=("$root/native/aarch64-apple-darwin/libhirsel_darwin_$part.a")
    fi
done
xcrun clang "${flags[@]}" -fobjc-arc "$root/native/desktop_test.m" \
    "${archives[@]}" -framework CoreMedia -framework CoreVideo \
    -framework AppKit -framework QuartzCore -framework Metal -framework UserNotifications \
    -framework LocalAuthentication -framework AVKit -framework AVFoundation -framework PDFKit \
    -framework MapKit -framework QuickLookUI -framework ImageIO -framework CoreImage \
    -framework WebKit -o "$stage/test-desktop"
mkdir "$stage/plain"
"$stage/test-desktop" "$stage/plain"

# Also exercise bundle-only paths without registering a handler or opening
# an app via Launch Services. Notification Center is intercepted in-process.
contents="$stage/Fixture.app/Contents"
mkdir -p "$contents/MacOS" "$contents/Resources/clips" "$stage/bundled"
cp "$stage/test-desktop" "$contents/MacOS/test-desktop"
cp "$stage/plain/silent.wav" "$contents/Resources/clips/silent.wav"
ln -s silent.wav "$contents/Resources/clips/symlink.wav"
ln -s clips "$contents/Resources/other"
cat >"$contents/Info.plist" <<PLIST
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>test-desktop</string>
<key>CFBundleIdentifier</key><string>$identifier</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>LSUIElement</key><true/>
<key>HirselExternalURLSchemes</key><array>
  <string>hirsel-demo</string><string>tel</string><string>file</string>
  <string>javascript</string><string>data</string><string>https</string>
</array>
</dict></plist>
PLIST
"$contents/MacOS/test-desktop" "$stage/bundled"
"$contents/MacOS/test-desktop" --reopen
