#!/usr/bin/env bash
# No input monitoring, active desktop, external applications or personal pasteboard.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$root/../target"
stage=$(mktemp -d "$root/../target/desktop-test.XXXXXX")
trap 'rm -rf "$stage"' EXIT
for part in win gpu document; do
    "${HIRSEL:-hirsel}" inspect "$root" --foreign-header "local/ui_host_darwin@0/${part}_native" > "$stage/hdar${part:0:1}_abi.h"
done
xcrun clang -Wall -Werror -fobjc-arc -I"$stage" "$root/native/desktop_test.m" \
    "$root/native/aarch64-apple-darwin/libhirsel_darwin_win.a" \
    "$root/native/aarch64-apple-darwin/libhirsel_darwin_gpu.a" \
    "$root/native/aarch64-apple-darwin/libhirsel_darwin_document.a" \
    -framework AppKit -framework QuartzCore -framework Metal -framework UserNotifications -o "$stage/test-desktop"
mkdir "$stage/plain"
"$stage/test-desktop" "$stage/plain"

# Also exercise bundle-only paths without registering a handler or opening
# an app via Launch Services. Notification Center is intercepted in-process.
contents="$stage/Fixture.app/Contents"
mkdir -p "$contents/MacOS" "$stage/bundled"
cp "$stage/test-desktop" "$contents/MacOS/test-desktop"
cat >"$contents/Info.plist" <<'PLIST'
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>test-desktop</string>
<key>CFBundleIdentifier</key><string>local.hirsel.desktop-fixture</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>LSUIElement</key><true/>
</dict></plist>
PLIST
"$contents/MacOS/test-desktop" "$stage/bundled"
