#!/usr/bin/env bash
# Exercises the window archive in a local AppKit session without moving the mouse.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
"${HIRSEL:-hirsel}" inspect "$root" --foreign-header local/ui_host_darwin@0/win_native > "$stage/hdarw_abi.h"
xcrun clang -Wall -Werror -I"$stage" "$root/native/pointer_test.m" \
    "$root/native/aarch64-apple-darwin/libhirsel_darwin_win.a" \
    -framework AppKit -framework QuartzCore -o "$stage/test-pointer"
"$stage/test-pointer"
