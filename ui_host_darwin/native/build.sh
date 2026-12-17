#!/usr/bin/env bash
set -euo pipefail

# Builds the FFI-3 archives of ui_host_darwin with the toolchain's Darwin foreign kit
# (pinned clang + pinned Zig Darwin headers; no Xcode SDK is read) and pins them in hirsel.hcfg.
HIRSEL="${HIRSEL:-hirsel}"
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
for part in win text gpu document; do
    file="$OUT_DIR/libhirsel_darwin_$part.a"
    [ -f "$file" ] || printf '!<arch>\n' > "$file"
done

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
for part in win text gpu document; do
    "$HIRSEL" inspect "$ROOT" --foreign-header "local/ui_host_darwin@0/${part}_native" > "$stage/hdar${part:0:1}_abi.h"
done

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

for part in win text gpu document; do
    echo "== Compiling darwin_$part.c -> libhirsel_darwin_$part.a =="
    "$darwin_kit/darwin-cc" $CFLAGS -fblocks -I"$ROOT/native" -c "$ROOT/native/darwin_$part.c" -o "$stage/darwin_$part.o"
    "$darwin_kit/foreign-archive.sh" --native "$stage/libhirsel_darwin_$part.a" "$stage/darwin_$part.o"
done

if command -v xcrun >/dev/null 2>&1 && xcrun -sdk macosx --find metal >/dev/null 2>&1; then
    echo "== Compiling shaders/uber.metal -> uber.metallib =="
    xcrun -sdk macosx metal -c "$ROOT/../shaders/uber.metal" -o "$stage/uber.air"
    xcrun -sdk macosx metallib "$stage/uber.air" -o "$OUT_DIR/uber.metallib"
fi

python3 - "$ROOT/hirsel.hcfg" "$stage" "$OUT_DIR" <<'PY'
import hashlib, pathlib, re, sys
p, stage, out = map(pathlib.Path, sys.argv[1:])
s = p.read_text()
for name in ("win", "text", "gpu", "document"):
    archive = stage / f"libhirsel_darwin_{name}.a"
    data = archive.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    print(f"{name}_native sha256: {sha}")
    (out / archive.name).write_bytes(data)
    s = re.sub(
        rf'(libhirsel_darwin_{name}\.a",\s*sha256:\s*")[0-9a-f]{{64}}(")',
        rf'\g<1>{sha}\g<2>',
        s,
    )
p.write_text(s)
PY
echo "Updated $ROOT/hirsel.hcfg pins."
