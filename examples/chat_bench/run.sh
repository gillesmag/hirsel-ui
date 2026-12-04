#!/usr/bin/env bash
# Builds the chat benchmark and runs it the way the gpuix baseline was run: release build,
# pinned to four cores, five runs, medians. Run from the repository root.
#   CORES=0-3 RUNS=5 examples/chat_bench/run.sh
# Writes out/chat_bench_raw.txt (every line of every run) and out/chat_bench_report.txt.
set -eu
H="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
CORES="${CORES:-0-3}"; RUNS="${RUNS:-5}"
mkdir -p out
"$H" build --release -o out/chat_bench examples/chat_bench >/dev/null
RAW=out/chat_bench_raw.txt
: > "$RAW"
echo "# load average before: $(cut -d' ' -f1-3 /proc/loadavg)" >> "$RAW"
for i in $(seq 1 "$RUNS"); do
  for turns in 1 1000 10000; do
    # A cold mount in a fresh process, with the whole process's wall time and peak memory.
    start=$(date +%s%N)
    taskset -c "$CORES" /usr/bin/time -f "chat.process turns=$turns rss_kb=%M" ./out/chat_bench mount "$turns" >> "$RAW" 2>&1
    end=$(date +%s%N)
    echo "chat.process_wall turns=$turns wall_us=$(( (end - start) / 1000 ))" >> "$RAW"
  done
  for turns in 1000 10000; do
    taskset -c "$CORES" ./out/chat_bench frames "$turns" | sed "s/^chat\.\([a-z_]*\)\.\(a11y\|plain\) /chat.\1.\2 turns=$turns /" >> "$RAW"
  done
  taskset -c "$CORES" ./out/chat_bench infinite 1000 >> "$RAW"
done
echo "# load average after: $(cut -d' ' -f1-3 /proc/loadavg)" >> "$RAW"
echo "# binary bytes: $(stat -c %s out/chat_bench)" >> "$RAW"
python3 "$(dirname "$0")/median.py" "$RAW" > out/chat_bench_report.txt
cat out/chat_bench_report.txt
