#!/usr/bin/env bash
set -euo pipefail

HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
HIRSEL_REPO="${HIRSEL_REPO:-/workspace/hirsel}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="$ROOT/native/aarch64-apple-darwin"
mkdir -p "$OUT_DIR"

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_darwin@0/win_native > "$OUT_DIR/hdarw_abi.h"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_darwin@0/gpu_native > "$OUT_DIR/hdarg_abi.h"

CC="$HIRSEL_REPO/tools/native-toolchain/darwin/foreign-cc.sh"
AR_SCRIPT="$HIRSEL_REPO/tools/native-toolchain/darwin/foreign-archive.sh"
CFLAGS="-O2 -fno-objc-msgsend-selector-stubs -fno-autolink -Wall -Wextra -I$OUT_DIR"

echo "== Compiling darwin_win.c -> libhirsel_darwin_win.a =="
"$CC" $CFLAGS -c "$ROOT/native/darwin_win.c" -o "$OUT_DIR/darwin_win.o"
"$AR_SCRIPT" "$OUT_DIR/libhirsel_darwin_win.a" "$OUT_DIR/darwin_win.o"

echo "== Compiling darwin_gpu.c -> libhirsel_darwin_gpu.a =="
"$CC" $CFLAGS -c "$ROOT/native/darwin_gpu.c" -o "$OUT_DIR/darwin_gpu.o"
"$AR_SCRIPT" "$OUT_DIR/libhirsel_darwin_gpu.a" "$OUT_DIR/darwin_gpu.o"

if command -v xcrun >/dev/null 2>&1; then
    echo "== Compiling shaders/uber.metal -> uber.metallib =="
    xcrun -sdk macosx metal -c "$ROOT/../shaders/uber.metal" -o "$OUT_DIR/uber.air"
    xcrun -sdk macosx metallib "$OUT_DIR/uber.air" -o "$OUT_DIR/uber.metallib"
fi

WIN_SHA=$(shasum -a 256 "$OUT_DIR/libhirsel_darwin_win.a" | awk '{print $1}')
GPU_SHA=$(shasum -a 256 "$OUT_DIR/libhirsel_darwin_gpu.a" | awk '{print $1}')
echo "win_native sha256: $WIN_SHA"
echo "gpu_native sha256: $GPU_SHA"
