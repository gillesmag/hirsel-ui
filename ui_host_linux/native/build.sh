#!/usr/bin/env bash
set -euo pipefail

HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
if [ -z "${CC:-}" ]; then
    if [ -x "/workspace/hirsel/tools/buck2/toolchains/llvm-files/bin/clang" ]; then
        CC="/workspace/hirsel/tools/buck2/toolchains/llvm-files/bin/clang"
    elif command -v clang >/dev/null 2>&1; then
        CC="clang"
    else
        CC="cc"
    fi
fi
AR="${AR:-ar}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TRIPLE="${1:-x86_64-unknown-linux-gnu}"
OUT_DIR="$ROOT/native/$TRIPLE"
mkdir -p "$OUT_DIR"
# Ensure archive paths exist for initial bootstrap before hirsel inspect --foreign-header.
[ -f "$OUT_DIR/libhirsel_linux_win.a" ] || printf '!<arch>\n' > "$OUT_DIR/libhirsel_linux_win.a"
[ -f "$OUT_DIR/libhirsel_linux_gpu.a" ] || printf '!<arch>\n' > "$OUT_DIR/libhirsel_linux_gpu.a"

echo "== Generating FFI-3 ABI headers via hirsel inspect --foreign-header =="
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_linux@0/win_native > "$OUT_DIR/hlinw_abi.h"
"$HIRSEL" inspect "$ROOT" --foreign-header local/ui_host_linux@0/gpu_native > "$OUT_DIR/hling_abi.h"

echo "== Embedding compiled post.{vert,frag}.spv for multi-pass BackdropBlur & KIND_LAYER =="
python3 - "$ROOT/../shaders/post.vert.spv" "$ROOT/../shaders/post.frag.spv" "$OUT_DIR/post_spv_embedded.h" <<'PY'
import pathlib, struct, sys
v_bytes = pathlib.Path(sys.argv[1]).read_bytes()
f_bytes = pathlib.Path(sys.argv[2]).read_bytes()
def fmt(name, data):
    words = struct.unpack(f"<{len(data)//4}I", data)
    body = ", ".join(f"0x{w:08x}u" for w in words)
    return f"static const uint32_t {name}[] = {{ {body} }};\n"
out = "// Auto-generated from shaders/post.{vert,frag}.spv\n" + fmt("k_post_vert_spv", v_bytes) + fmt("k_post_frag_spv", f_bytes)
pathlib.Path(sys.argv[3]).write_text(out)
PY

CFLAGS="-O2 -fPIC -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-stack-protector -fno-asynchronous-unwind-tables -Wall -Wextra -I$OUT_DIR"

echo "== Compiling linux_win.c -> libhirsel_linux_win.a =="
"$CC" $CFLAGS -c "$ROOT/native/linux_win.c" -o "$OUT_DIR/linux_win.o"
rm -f "$OUT_DIR/libhirsel_linux_win.a"
"$AR" rcs "$OUT_DIR/libhirsel_linux_win.a" "$OUT_DIR/linux_win.o"

echo "== Compiling linux_gpu.c -> libhirsel_linux_gpu.a =="
"$CC" $CFLAGS -c "$ROOT/native/linux_gpu.c" -o "$OUT_DIR/linux_gpu.o"
rm -f "$OUT_DIR/libhirsel_linux_gpu.a"
"$AR" rcs "$OUT_DIR/libhirsel_linux_gpu.a" "$OUT_DIR/linux_gpu.o"

WIN_SHA=$(sha256sum "$OUT_DIR/libhirsel_linux_win.a" | awk '{print $1}')
GPU_SHA=$(sha256sum "$OUT_DIR/libhirsel_linux_gpu.a" | awk '{print $1}')
echo "win_native sha256: $WIN_SHA"
echo "gpu_native sha256: $GPU_SHA"

python3 - "$ROOT/hirsel.hcfg" "$WIN_SHA" "$GPU_SHA" <<'PY'
import pathlib, re, sys
p = pathlib.Path(sys.argv[1])
win_sha, gpu_sha = sys.argv[2], sys.argv[3]
s = p.read_text()
s = re.sub(
    r'(libhirsel_linux_win\.a",\s*sha256:\s*")[0-9a-f]{64}(")',
    rf'\g<1>{win_sha}\g<2>',
    s,
)
s = re.sub(
    r'(libhirsel_linux_gpu\.a",\s*sha256:\s*")[0-9a-f]{64}(")',
    rf'\g<1>{gpu_sha}\g<2>',
    s,
)
p.write_text(s)
PY
echo "Updated $ROOT/hirsel.hcfg pins."
