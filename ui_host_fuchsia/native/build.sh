#!/usr/bin/env bash
set -euo pipefail

HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
TRIPLE="${1:-x86_64-unknown-fuchsia}"
CLANG="${CLANG:-clang}"
AR="${AR:-llvm-ar}"
FUCHSIA_SYSROOT="${FUCHSIA_SYSROOT:?Set FUCHSIA_SYSROOT to the Fuchsia SDK arch sysroot}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="$ROOT/native/$TRIPLE"
mkdir -p "$OUT_DIR"

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_fuchsia@0/win_native > "$OUT_DIR/hfucw_abi.h"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_fuchsia@0/gpu_native > "$OUT_DIR/hfucg_abi.h"

EXTRA_FLAGS=""
if [ "$TRIPLE" = "aarch64-unknown-fuchsia" ]; then
    # Reserve x18 (shadow call stack) and x21 per Fuchsia AArch64 ABI!
    EXTRA_FLAGS="-ffixed-x18 -ffixed-x21"
fi

CFLAGS="--target=$TRIPLE --sysroot=$FUCHSIA_SYSROOT -O2 -fPIC -fno-asynchronous-unwind-tables $EXTRA_FLAGS -Wall -Wextra -I$OUT_DIR"

echo "== Compiling fuchsia_win.c -> libhirsel_fuchsia_win.a =="
"$CLANG" $CFLAGS -c "$ROOT/native/fuchsia_win.c" -o "$OUT_DIR/fuchsia_win.o"
rm -f "$OUT_DIR/libhirsel_fuchsia_win.a"
"$AR" rcs "$OUT_DIR/libhirsel_fuchsia_win.a" "$OUT_DIR/fuchsia_win.o"

echo "== Compiling fuchsia_gpu.c -> libhirsel_fuchsia_gpu.a =="
"$CLANG" $CFLAGS -c "$ROOT/native/fuchsia_gpu.c" -o "$OUT_DIR/fuchsia_gpu.o"
rm -f "$OUT_DIR/libhirsel_fuchsia_gpu.a"
"$AR" rcs "$OUT_DIR/libhirsel_fuchsia_gpu.a" "$OUT_DIR/fuchsia_gpu.o"

WIN_SHA=$(sha256sum "$OUT_DIR/libhirsel_fuchsia_win.a" | awk '{print $1}')
GPU_SHA=$(sha256sum "$OUT_DIR/libhirsel_fuchsia_gpu.a" | awk '{print $1}')
echo "win_native sha256: $WIN_SHA"
echo "gpu_native sha256: $GPU_SHA"
