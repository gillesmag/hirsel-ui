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

echo "== Copying system TTF fonts for pure-Hirsel Windfoil rendering =="
cp /usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf "$DIST/fonts/"
cp /usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf "$DIST/fonts/"
cp /usr/share/fonts/truetype/liberation/LiberationSans-Italic.ttf "$DIST/fonts/"
cp /usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf "$DIST/fonts/"

echo "Built web bundle in $DIST:"
ls -lh "$DIST" "$DIST/sdk"
