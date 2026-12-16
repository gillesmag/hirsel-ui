#!/usr/bin/env bash
# No Accessibility permission. All synthetic events stay inside this AppKit process.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
xcrun clang -Wall -Werror "$root/native/frame_trace_test.c" -o "$stage/recorder-test"
"$stage/recorder-test"
for part in win gpu; do
    "${HIRSEL:-hirsel}" inspect "$root" --foreign-header "local/ui_host_darwin@0/${part}_native" > "$stage/$part.h"
done
lib="$root/native/aarch64-apple-darwin"
xcrun clang -Wall -Werror -fobjc-arc -I"$stage" "$root/native/trace_test.m" \
    "$lib/libhirsel_darwin_win.a" "$lib/libhirsel_darwin_gpu.a" \
    -framework AppKit -framework QuartzCore -framework Metal -o "$stage/trace-test"
"$stage/trace-test"
