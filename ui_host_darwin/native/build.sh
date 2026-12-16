#!/usr/bin/env bash
set -euo pipefail

# Builds the FFI-3 archives of ui_host_darwin with the toolchain's Darwin foreign kit
# (pinned clang + pinned Zig Darwin headers; no Xcode SDK is read) and pins them in hirsel.hcfg.
HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TRIPLE="aarch64-apple-darwin"
OUT_DIR="$ROOT/native/$TRIPLE"
mkdir -p "$OUT_DIR"

HIRSEL_BIN="$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$(command -v "$HIRSEL")")"
darwin_kit="${HIRSEL_DARWIN_KIT:-$(dirname "$HIRSEL_BIN")/libexec/hirsel/darwin-foreign}"
# A cargo-built toolchain ships no kit; the standalone installation's kit carries the same pins.
if [ ! -x "$darwin_kit/darwin-cc" ] && [ -x "$HOME/.hirsel/current/libexec/hirsel/darwin-foreign/darwin-cc" ]; then
    darwin_kit="$HOME/.hirsel/current/libexec/hirsel/darwin-foreign"
fi
if [ ! -x "$darwin_kit/darwin-cc" ]; then
    echo "no Darwin foreign kit at $darwin_kit; set HIRSEL_DARWIN_KIT" >&2
    exit 1
fi
# The kit downloads its pinned compiler and headers here once and reuses them.
SCRATCH="${HIRSEL_DARWIN_SCRATCH:-$HOME/.cache/hirsel-darwin-kit}"
mkdir -p "$SCRATCH"
. "$darwin_kit/foreign-env.sh"
darwin_setup "$SCRATCH"
trap 'rm -rf "$stage"' EXIT

# Ensure archive paths exist for initial bootstrap before hirsel inspect --foreign-header.
[ -f "$OUT_DIR/libhirsel_darwin_win.a" ] || printf '!<arch>\n' > "$OUT_DIR/libhirsel_darwin_win.a"
[ -f "$OUT_DIR/libhirsel_darwin_text.a" ] || printf '!<arch>\n' > "$OUT_DIR/libhirsel_darwin_text.a"
[ -f "$OUT_DIR/libhirsel_darwin_gpu.a" ] || printf '!<arch>\n' > "$OUT_DIR/libhirsel_darwin_gpu.a"

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_darwin@0/win_native > "$stage/hdarw_abi.h"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_darwin@0/text_native > "$stage/hdart_abi.h"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_darwin@0/gpu_native > "$stage/hdarg_abi.h"

# Embed shaders/uber.metal so the GPU archive compiles it itself: no file or Xcode at run time.
python3 -c '
import sys
data = open(sys.argv[1], "rb").read() + b"\0"
print("static const unsigned char UBER_METAL_SRC[] = {")
for i in range(0, len(data), 16):
    print("    " + "".join(f"{byte}," for byte in data[i:i + 16]))
print("};")
' "$ROOT/../shaders/uber.metal" > "$stage/uber_metal_src.h"

CFLAGS="-std=c11 -O2 -fPIC -Wall -Wextra -Wno-unterminated-string-initialization -I$stage"

echo "== Compiling darwin_win.c -> libhirsel_darwin_win.a =="
"$darwin_kit/darwin-cc" $CFLAGS -c "$ROOT/native/darwin_win.c" -o "$stage/darwin_win.o"
rm -f "$OUT_DIR/libhirsel_darwin_win.a"
"$darwin_kit/foreign-archive.sh" --native "$OUT_DIR/libhirsel_darwin_win.a" "$stage/darwin_win.o"

echo "== Compiling darwin_text.c -> libhirsel_darwin_text.a =="
"$darwin_kit/darwin-cc" $CFLAGS -c "$ROOT/native/darwin_text.c" -o "$stage/darwin_text.o"
rm -f "$OUT_DIR/libhirsel_darwin_text.a"
"$darwin_kit/foreign-archive.sh" --native "$OUT_DIR/libhirsel_darwin_text.a" "$stage/darwin_text.o"

echo "== Compiling darwin_gpu.c -> libhirsel_darwin_gpu.a =="
"$darwin_kit/darwin-cc" $CFLAGS -fblocks -I"$ROOT/native" -c "$ROOT/native/darwin_gpu.c" -o "$stage/darwin_gpu.o"
rm -f "$OUT_DIR/libhirsel_darwin_gpu.a"
"$darwin_kit/foreign-archive.sh" --native "$OUT_DIR/libhirsel_darwin_gpu.a" "$stage/darwin_gpu.o"

if command -v xcrun >/dev/null 2>&1 && xcrun -sdk macosx --find metal >/dev/null 2>&1; then
    echo "== Compiling shaders/uber.metal -> uber.metallib =="
    xcrun -sdk macosx metal -c "$ROOT/../shaders/uber.metal" -o "$stage/uber.air"
    xcrun -sdk macosx metallib "$stage/uber.air" -o "$OUT_DIR/uber.metallib"
fi

WIN_SHA=$(shasum -a 256 "$OUT_DIR/libhirsel_darwin_win.a" | awk '{print $1}')
TEXT_SHA=$(shasum -a 256 "$OUT_DIR/libhirsel_darwin_text.a" | awk '{print $1}')
GPU_SHA=$(shasum -a 256 "$OUT_DIR/libhirsel_darwin_gpu.a" | awk '{print $1}')
echo "win_native sha256: $WIN_SHA"
echo "text_native sha256: $TEXT_SHA"
echo "gpu_native sha256: $GPU_SHA"

python3 - "$ROOT/hirsel.hcfg" "$WIN_SHA" "$TEXT_SHA" "$GPU_SHA" <<'PY'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
s = p.read_text()
for name, sha in zip(("win", "text", "gpu"), sys.argv[2:]):
    s = re.sub(
        rf'(libhirsel_darwin_{name}\.a",\s*sha256:\s*")[0-9a-f]{{64}}(")',
        rf'\g<1>{sha}\g<2>',
        s,
    )
p.write_text(s)
PY
echo "Updated $ROOT/hirsel.hcfg pins."
