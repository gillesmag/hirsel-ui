#!/usr/bin/env bash
# Exercises the window archive in a local AppKit session without moving the mouse.
set -euo pipefail
case "${1:-}" in
    ""|--build-only) ;;
    *) echo "usage: $0 [--build-only]" >&2; exit 2 ;;
esac
root="$(cd "$(dirname "$0")/.." && pwd)"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
"${HIRSEL:-hirsel}" inspect "$root" --foreign-header local/ui_host_darwin@0/win_native > "$stage/hdarw_abi.h"
contents="$stage/Pointer Test.app/Contents"
mkdir -p "$contents/MacOS"
cat > "$contents/Info.plist" <<'PLIST'
<plist version="1.0"><dict>
    <key>CFBundleName</key><string>Pointer Test</string>
    <key>CFBundleExecutable</key><string>test-pointer</string>
    <key>CFBundleIdentifier</key><string>local.hirsel.pointer-test</string>
    <key>CFBundlePackageType</key><string>APPL</string>
</dict></plist>
PLIST
xcrun clang -Wall -Werror -I"$stage" "$root/native/pointer_test.m" \
    "$root/native/aarch64-apple-darwin"/libhirsel_darwin_{win,gpu}.a \
    -framework AppKit -framework QuartzCore -framework Metal -framework CoreVideo -o "$contents/MacOS/test-pointer"
if [ "${1:-}" = --build-only ]; then exit 0; fi
"$contents/MacOS/test-pointer"
