"""Medians over the runs in a raw chat_bench log: one line per measure, same `key=value` form."""
import re
import statistics
import sys

runs = {}
order = []
for line in open(sys.argv[1]):
    line = line.rstrip("\n")
    if line.startswith("#"):
        print(line)
        continue
    name, _, rest = line.partition(" ")
    pairs = re.findall(r"(\w+)=(\d+)(?![\d/])", rest)
    ident = name
    for key, value in pairs:
        if key in ("turns", "count"):
            ident += f" {key}={value}"
    if ident not in runs:
        runs[ident] = {}
        order.append(ident)
    for key, value in pairs:
        if key not in ("turns", "count"):
            runs[ident].setdefault(key, []).append(int(value))

for ident in order:
    fields = " ".join(
        f"{key}={int(statistics.median(values))}" for key, values in runs[ident].items()
    )
    count = max((len(v) for v in runs[ident].values()), default=0)
    print(f"{ident} runs={count} {fields}")
