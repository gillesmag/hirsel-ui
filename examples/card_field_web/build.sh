#!/usr/bin/env bash
set -euo pipefail

# Builds the card field for the browser into dist/: the Wasm module and its TypeScript SDK,
# the browser host and its shaders, and two fonts from this machine.
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DIST="$ROOT/examples/card_field_web/dist"
HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
if [ ! -x "$HIRSEL" ]; then
  HIRSEL="$(command -v hirsel)"
fi

rm -rf "$DIST"
mkdir -p "$DIST/web/shaders" "$DIST/fonts"

echo "== Building card field WASM + TypeScript SDK =="
"$HIRSEL" sdk ts "$ROOT/examples/card_field_web" --target wasm32 -o "$DIST/sdk"

echo "== Staging browser host runtime and WGSL shaders =="
cp "$ROOT/ui_host_web/web/host.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/a11y_dom.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/renderer_webgpu.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/renderer_webgl2.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/shaders/uber.wgsl" "$DIST/web/shaders/"
cp "$ROOT/ui_host_web/web/shaders/post.wgsl" "$DIST/web/shaders/"
cp "$ROOT/examples/card_field_web/index.html" "$DIST/"

# text.ttf is the panel's face, digits.ttf the numbers on the cards. The first pair found is
# used; with neither, the page runs on the built-in geometric face.
echo "== Copying system TTF fonts =="
copy_first() {
  local dest="$1"; shift
  for src in "$@"; do
    if [ -f "$src" ]; then cp "$src" "$DIST/fonts/$dest"; return 0; fi
  done
  echo "no font found for $dest; the built-in face is used" >&2
}
copy_first text.ttf \
  "/System/Library/Fonts/Supplemental/Arial.ttf" \
  "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"
copy_first digits.ttf \
  "/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf" \
  "/System/Library/Fonts/Supplemental/Arial Bold.ttf" \
  "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"

echo "Built web bundle in $DIST:"
ls -lh "$DIST" "$DIST/sdk"
