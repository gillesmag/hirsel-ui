#!/usr/bin/env bash
# Build the independent browser login plugin with the shared pinned kit.
set -euo pipefail
HIRSEL="${HIRSEL:-hirsel}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST="$ROOT/../ui_host_darwin/native"
"$ROOT/../tools/pyra/macos-bindings" --check "$ROOT/login_bridge.json"
# shellcheck source=ui_host_darwin/native/setup-kit.sh
. "$HOST/setup-kit.sh"
: "${stage:?}" "${darwin_kit:?}"
lib="$ROOT/native/aarch64-apple-darwin/libhirsel_darwin_login.a"
mkdir -p "$(dirname "$lib")"
[ -f "$lib" ] || printf '!<arch>\n' >"$lib"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_login_darwin@0/login_native >"$stage/hdarl_abi.h"
"$darwin_kit/darwin-cc" -std=c11 -O2 -Wall -Wextra -Wno-unterminated-string-initialization -fPIC -fblocks -I"$stage" -I"$HOST" \
    -c "$ROOT/native/darwin_login.c" -o "$stage/login.o"
"$darwin_kit/foreign-archive.sh" --native "$stage/libhirsel_darwin_login.a" "$stage/login.o"
python3 "$HOST/pin-archives.py" --publish "$ROOT" "$stage"
