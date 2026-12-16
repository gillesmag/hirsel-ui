#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DIST="$ROOT/examples/workbench_web/dist"
HIRSEL="${HIRSEL:-/home/gm/.local/share/hirsel-cargo/hirsel}"
if [ ! -x "$HIRSEL" ]; then
  HIRSEL="$(command -v hirsel)"
fi

rm -rf "$DIST"
mkdir -p "$DIST/web/shaders" "$DIST/fonts"

echo "== Building Hirsel Studio Workbench WASM + TypeScript SDK =="
"$HIRSEL" sdk ts "$ROOT/examples/workbench_web" --target wasm32 -o "$DIST/sdk"

echo "== Staging browser host runtime and WGSL shaders =="
cp "$ROOT/ui_host_web/web/host.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/a11y_dom.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/notify.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/renderer_webgpu.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/renderer_webgl2.js" "$DIST/web/"
cp "$ROOT/ui_host_web/web/shaders/uber.wgsl" "$DIST/web/shaders/"
cp "$ROOT/ui_host_web/web/shaders/post.wgsl" "$DIST/web/shaders/"
cp "$ROOT/examples/workbench_web/index.html" "$DIST/"

echo "== Generating the local interaction viewer =="
node "$ROOT/tools/studio/lab.mjs" report --output "$DIST/interactions/index.html"

echo "== Copying system TTF fonts for pure-Hirsel Windfoil rendering =="
if [[ "$(uname -s)" == Darwin ]]; then
    # Use the local system faces for the development preview only.
    fonts="/System/Library/Fonts/Supplemental"
    cp "$fonts/Arial.ttf" "$DIST/fonts/LiberationSans-Regular.ttf"
    cp "$fonts/Arial Bold.ttf" "$DIST/fonts/LiberationSans-Bold.ttf"
    cp "$fonts/Arial Italic.ttf" "$DIST/fonts/LiberationSans-Italic.ttf"
    cp "$fonts/Andale Mono.ttf" "$DIST/fonts/NotoSansMono-Regular.ttf"
else
    cp /usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf "$DIST/fonts/"
    cp /usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf "$DIST/fonts/"
    cp /usr/share/fonts/truetype/liberation/LiberationSans-Italic.ttf "$DIST/fonts/"
    cp /usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf "$DIST/fonts/"
fi

echo "Built web bundle in $DIST:"
ls -lh "$DIST" "$DIST/sdk"
