#!/usr/bin/env bash
# Reruns the gpuix chat baseline on Linux, headless, pinned to 4 cores.
# Needs a gpuix checkout built as README.md here describes.
#   GPUIX_DIR      the gpuix checkout (default /tmp/ref-gpuix)
#   GPUIX_SCRATCH  a directory holding `buntool/` (npm i bun) and `gpuix-home/` (a HOME whose
#                  .local/share/fonts has DejaVu Sans); results are written there too
set -u
S="${GPUIX_SCRATCH:?set GPUIX_SCRATCH}"
GPUIX_DIR="${GPUIX_DIR:-/tmp/ref-gpuix}"
export PATH="$S/buntool/node_modules/.bin:$PATH"
export HOME="$S/gpuix-home" GPUIX_FONT_SANS="Liberation Sans" GPUIX_FONT_MONO="Noto Sans Mono" NODE_ENV=production
unset DISPLAY WAYLAND_DISPLAY
CORES="${CORES:-0-3}"; RUNS="${RUNS:-5}"; OUT="${OUT:-$S/gpuix-baseline-raw.txt}"
cd "$GPUIX_DIR/examples"
: > "$OUT"
for i in $(seq 1 "$RUNS"); do
  echo "== vitest run $i" >> "$OUT"
  taskset -c "$CORES" bunx vitest run --no-file-parallelism chat.perf.test.tsx 2>&1 | grep -a "\[chat.perf\]" >> "$OUT"
done
for turns in 1000 10000; do
  for i in $(seq 1 "$RUNS"); do
    echo "== scroll TURNS=$turns run $i" >> "$OUT"
    TURNS=$turns SAFE_MDX=1 taskset -c "$CORES" bun baseline-scroll.tsx 2>&1 | grep -a "^{" >> "$OUT"
  done
done
for turns in 1 1000 10000; do
  for i in $(seq 1 "$RUNS"); do
    echo "== rss TURNS=$turns (mount only) run $i" >> "$OUT"
    TURNS=$turns SAFE_MDX=1 MOUNT_ONLY=1 taskset -c "$CORES" /usr/bin/time -v bun baseline-scroll.tsx 2>&1 | grep -a "^{\|Maximum resident" >> "$OUT"
  done
done
cat "$OUT"
