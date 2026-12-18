#!/usr/bin/env bash
# Build the small C adapters with the pinned foreign kit. The optional
# application-side code is built separately with Apple's Swift compiler.
set -euo pipefail
HIRSEL="${HIRSEL:-hirsel}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST="$ROOT/../ui_host_darwin/native"
# shellcheck source=ui_host_darwin/native/setup-kit.sh
. "$HOST/setup-kit.sh"
: "${stage:?}" "${darwin_kit:?}"
out="$ROOT/native/aarch64-apple-darwin"
mkdir -p "$out"
parts=(store keychain google photos camera microphone audio screen location bluetooth contacts calendar spotlight icloud hotkeys)
for part in "${parts[@]}"; do
    lib="$out/libhirsel_darwin_$part.a"
    [ -f "$lib" ] || printf '!<arch>\n' >"$lib"
done
for part in "${parts[@]}"; do
    kind=$(echo "$part" | tr '[:lower:]' '[:upper:]')
    "$HIRSEL" inspect "$ROOT" --foreign-header "local/ui_apple_darwin@0/${part}_native" >"$stage/happle_abi.h"
    "$darwin_kit/darwin-cc" -std=c11 -O2 -Wall -Wextra -Wno-unterminated-string-initialization \
        -fPIC -fblocks -D"$kind" -I"$stage" -I"$HOST" \
        -c "$ROOT/native/darwin_apple.c" -o "$stage/$part.o"
    "$darwin_kit/foreign-archive.sh" --native "$stage/libhirsel_darwin_$part.a" "$stage/$part.o"
done
python3 "$HOST/pin-archives.py" --publish "$ROOT" "$stage"
