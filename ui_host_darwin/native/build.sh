#!/usr/bin/env bash
set -euo pipefail

# Builds the FFI-3 archives of ui_host_darwin with the toolchain's Darwin foreign kit
# (pinned clang + pinned Zig Darwin headers; no Xcode SDK is read) and pins them in hirsel.hcfg.
HIRSEL="${HIRSEL:-hirsel}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TRIPLE="aarch64-apple-darwin"
OUT_DIR="$ROOT/native/$TRIPLE"
mkdir -p "$OUT_DIR"

# shellcheck source=ui_host_darwin/native/setup-kit.sh
. "$ROOT/native/setup-kit.sh"
: "${stage:?}" "${darwin_kit:?}"

parts=(win storage images restore controls video html maps viewer auth bundle preferences text gpu document folder foundation)

# Ensure archive paths exist for initial bootstrap before hirsel inspect --foreign-header.
for part in "${parts[@]}"; do
    file="$OUT_DIR/libhirsel_darwin_$part.a"
    [ -f "$file" ] || printf '!<arch>\n' > "$file"
done

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
for part in "${parts[@]}"; do
    prefix="${part:0:1}"
    if [ "$part" = folder ]; then prefix=fo; fi
    if [ "$part" = viewer ]; then prefix="vi"; fi
    "$HIRSEL" inspect "$ROOT" --foreign-header "local/ui_host_darwin@0/${part}_native" > "$stage/hdar${prefix}_abi.h"
done

# Embed shaders/uber.metal so the GPU archive compiles it itself: no file or Xcode at run time.
python3 "$ROOT/native/embed-metal.py" "$ROOT/../shaders/uber.metal" > "$stage/uber_metal_src.h"

cflags=(-std=c11 -O2 -fPIC -Wall -Wextra -Wno-unterminated-string-initialization -I"$stage")

for part in "${parts[@]}"; do
    echo "== Compiling darwin_$part.c -> libhirsel_darwin_$part.a =="
    "$darwin_kit/darwin-cc" "${cflags[@]}" -fblocks -I"$ROOT/native" -c "$ROOT/native/darwin_$part.c" -o "$stage/darwin_$part.o"
    "$darwin_kit/foreign-archive.sh" --native "$stage/libhirsel_darwin_$part.a" "$stage/darwin_$part.o"
done

# Some Xcode installs include the driver but omit the optional Metal
# toolchain. The embedded source is always built and works without it.
if command -v xcrun >/dev/null 2>&1 && xcrun -sdk macosx metal --version >/dev/null 2>&1; then
    echo "== Compiling shaders/uber.metal -> uber.metallib =="
    xcrun -sdk macosx metal -c "$ROOT/../shaders/uber.metal" -o "$stage/uber.air"
    xcrun -sdk macosx metallib "$stage/uber.air" -o "$OUT_DIR/uber.metallib"
fi

python3 "$ROOT/native/pin-archives.py" --publish "$ROOT" "$stage"
