#!/usr/bin/env bash
# An optional app host, separate from the SDK-independent foreign archives.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
if [ "$#" != 1 ]; then echo "usage: $0 output-directory" >&2; exit 2; fi
out="$1/libHirselAppleServices.dylib"
mkdir -p "$1"
# shellcheck source=ui_apple_darwin/host/features.sh
. "$here/features.sh"
apple_features "${HIRSEL_APPLE_SERVICES:-}"
options=(-swift-version 6)
if [ "${#APPLE_FLAGS[@]}" -gt 0 ]; then options+=("${APPLE_FLAGS[@]}"); fi
xcrun swiftc -emit-library -parse-as-library "${options[@]}" -O \
    -target arm64-apple-macos26.0 -module-name HirselAppleServices \
    -Xlinker -install_name -Xlinker '@executable_path/../Frameworks/libHirselAppleServices.dylib' \
    -Xlinker -current_version -Xlinker 1.0 \
    -Xlinker -compatibility_version -Xlinker 1.0 \
    "$here"/*.swift -o "$out"
# No constructors or non-OS dynamic dependencies in this host.
otool -l "$out" >"$1/host-commands.txt"
if grep -Eq 'sectname (__mod_init_func|__objc_nlclslist|__objc_nlcatlist|__init_offsets)' "$1/host-commands.txt"; then
    echo "Unexpected startup code in the Swift services host." >&2
    exit 1
fi
otool -L "$out" >"$1/host-libraries.txt"
if tail -n +3 "$1/host-libraries.txt" | grep -Ev '^[[:space:]]+(/System/Library/|/usr/lib/)' ; then
    echo "Unexpected library in the Swift services host." >&2
    exit 1
fi
