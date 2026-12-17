#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
"${HIRSEL:-hirsel}" inspect "$root" --foreign-header local/ui_host_darwin@0/text_native > "$stage/hdart_abi.h"
xcrun clang -Wall -Werror -I"$stage" "$root/native/text_test.m" \
    "$root/native/aarch64-apple-darwin/libhirsel_darwin_text.a" \
    -framework AppKit -framework CoreGraphics -framework CoreFoundation -o "$stage/test-text"
"$stage/test-text"
