# Chat example: hirsel-ui against gpuix

`examples/chat_app` replicates gpuix's chat example (`examples/chat.tsx` in
[gpuix](https://github.com/remorses/gpuix), a React renderer for GPUI). This page compares the
two on the operations gpuix's own `chat.perf.test.tsx` times. Measured 2026-12-04.

## Result

Medians of 5 runs each, both sides pinned to the same four cores, 1280 x 800 logical pixels at
scale 2, frames built into a scene and not rasterised. Times in milliseconds.

| Measure | gpuix | hirsel-ui | gpuix / hirsel-ui |
|---|---|---|---|
| **1,000 turns** | | | |
| Mount, in process (see note 1) | 226.8 (bun), 263.5 (node) | 21.1 cold, 10.7 warm | 11x cold |
| Mount, whole fresh process | 226.8 + runtime start | 44.3 | about 5x |
| Mount, cost of the 1,000 turns over a 1-turn mount | 88.9 | 13.7 | 6.5x |
| Idle frame p50 / p95 | 7.26 / 7.44 | 0.50 / 0.50 | 15x |
| Wheel frame, alternating ±160, p50 / p95 | 7.51 / 7.79 | 0.78 / 0.94 | 9.6x / 8.3x |
| Wheel frame, 200 steps down, p50 / p95 / max | 7.52 / 8.69 / 16.31 | 1.79 / 2.45 / 3.54 | 4.2x / 3.5x / 4.6x |
| Sidebar click (see note 2) p50 / max | 65.85 / 75.02 | 0.78 / 1.00 | not like for like |
| Peak memory, mount only | 134.1 MB | 10.6 MB | 13x |
| **10,000 turns** | | | |
| Mount, in process | 739.1 | 67.3 | 11x |
| Idle frame p50 / p95 | 12.67 / 13.66 | 0.50 / 0.50 | 25x |
| Wheel frame, alternating, p50 / p95 | 12.92 / 13.34 | 0.77 / 0.94 | 17x / 14x |
| Wheel frame, 200 steps down, p50 / p95 / max | 12.97 / 14.45 / 22.10 | 1.71 / 2.33 / 3.55 | 7.6x / 6.2x / 6.2x |
| Peak memory, mount only | 307.9 MB | 27.1 MB | 11x |
| **1 turn (the floor)** | | | |
| Mount, in process | 137.9 | 7.5 | 18x |
| Peak memory | 105.2 MB | 7.6 MB | 14x |

hirsel-ui is ahead on every measure taken on both sides.

The hirsel-ui column was measured again later on 2026-12-04, after the transcript gained
selectable text, a find bar, a streamed reply and the ported Markdown view. Mount and memory
went up with them (10,000 turns: 39.4 to 67.3 ms and 17.7 to 27.1 MB, most of it the richer
Markdown model parsed for every turn in `init`). Frame times went down, from two changes in
`ui_core` made for that run: a text is shaped once per layout pass instead of once per
measure and again for the layout, and the scene's overlap search starts at its newest page.
The gpuix column is the earlier run.

Measured on hirsel-ui only (1,000 turns, with the accessibility tree; 10,000 turns is the same
within 3 %):

| Measure | p50 | p95 | max |
|---|---|---|---|
| Wheel by a whole window (800 px), every row on screen new | 2.27 | 2.96 | 3.59 |
| Sidebar move, each of its 14 frames | 1.07 | 1.12 | 1.19 |
| Typing one character in the composer | 0.92 | 0.93 | 0.97 |
| Sending a message (user turn, then 16 frames of the reply streaming in) | 6.76 | 8.37 | 8.37 |
| Infinite chat, 1,000 messages: idle frame | 0.19 | 0.20 | 0.21 |
| Infinite chat: wheel 160 px up, pages landing on the way | 1.6 | 4.6 | 10.2 |

Not compared: gpuix's find-bar highlight (5.6 ms a keystroke there). hirsel-ui has a find bar
in the transcript now, but `chat_bench` does not time it yet.

### Notes on the table

1. **Mount.** gpuix's figure is `render(<ChatApp turnCount=1000 includeSafeMdx/>)` as the first
   thing in a process that already has its JavaScript runtime up: React's commit, every turn
   sent to Rust, font database, first frame. hirsel-ui's "cold" figure is the same span in a
   fresh process: loading four font files, `init` (which parses and highlights every turn's
   body), and the first frame. "Whole fresh process" is wall time from `exec` to exit of
   `chat_bench mount 1000`, so it also carries the Hirsel runtime's start and shutdown (about
   20 ms); the gpuix number in that row does not include starting bun or node, which adds
   more. "Warm" is a second mount in the same process.
2. **Sidebar click.** gpuix's figure goes through its automation client (locator lookup and
   asynchronous round trips) and so is mostly not frame time. hirsel-ui's figure is the pointer
   press, release and the first frame after it. Compare the hirsel-ui number with a frame
   budget, not with the gpuix number.
3. **Wheel.** On both sides the time covers the wheel event and every frame it causes. A wheel
   step that brings new rows on screen costs hirsel-ui two frames (the rows are laid out at an
   estimated height, measured, and laid out again); both are inside the figures. The alternating
   case moves back and forth over rows that are already measured, so it is one frame.

## What is and is not like for like

Like for like:

- Same machine, same four cores (`taskset -c 0-3`), same day, load average 1.3 to 2.8 on 48
  hardware threads during both sets of runs.
- Same window: 1280 x 800 logical pixels, scale factor 2.
- Same content: the 23 seed turns repeated to the turn count, opened by the Markdown stress
  turn (table, lists, code, callout), with the same strings, sizes and palette.
- Same fonts: Liberation Sans and Noto Sans Mono from `/usr/share/fonts/truetype`.
- Same stopping point: a frame is built, laid out with real text shaping, and painted into a
  scene of draw instances. Neither side rasterises or presents. (gpuix's own macOS test
  renderer also draws with Metal; the Linux stand-in used here does not.)
- Same percentile definition and sample counts (40 samples after 10 warm-ups; 200 for the
  steady scroll).

Not like for like, and which way it cuts:

- **How much is mounted.** gpuix keeps every turn as a retained React child and Rust element
  (7,750 elements for 1,000 turns) and limits only layout and paint to the rows near the
  window, so its frame grows with the turn count (7.3 ms at 1,000, 12.7 ms at 10,000).
  hirsel-ui's transcript mounts only the rows near the window (228 live nodes at the top of
  1,000 turns, 351 while scrolling), so its frame does not grow (0.50 ms at both). This is a
  design difference in the two examples, and it is most of the gap at 10,000 turns. gpuix's
  `<virtual-list>` can also be given an item count and a window; its chat example does not.
- **A JavaScript runtime.** gpuix's times include React and a bridge to Rust; that is what
  gpuix is. It is why the 1-turn floor is 138 ms and 105 MB against 6 ms and 6 MB.
- **Text shaping.** gpuix shapes with cosmic-text (through gpui); hirsel-ui shapes with its own
  `ui_text`. cosmic-text does more (bidirectional text, complex scripts, font fallback
  matching). The chat content is Latin text, which needs none of that; I did not compare the two
  layouts line by line.
- **Accessibility.** gpuix's test renderer builds an accessibility tree in every frame.
  hirsel-ui rebuilds its tree only when something listed changed or moved; the table uses the
  runs with `sync_a11y` in every frame (61 listed nodes). Without it the frames are 0 to 5 %
  faster.
- **Idle frames.** An idle hirsel-ui frame still builds the whole view and reconciles it, but
  memoised turns and unchanged layout are reused. gpui rebuilds its element tree every frame
  by design.
- **Not gpuix as shipped.** The Linux test renderer is a 73-line stand-in added for this
  comparison (`examples/chat_bench/gpuix`), and gpuix's budgets are tuned on Apple hardware.
  Ratios should carry to other machines better than the absolute times.
- **Feature depth.** gpuix's chat has text selection across elements and the find highlight;
  hirsel-ui's does not. hirsel-ui's Markdown, highlighter and diff are smaller than
  pulldown-cmark, syntect and gpuix's diff element.

Checks that the hirsel-ui frames do the work: every one of the 200 scroll steps changed the
scene (a checksum over its instance words), the scene holds 945 to 1,069 draw instances, all 8
sidebar presses hit their control, and 10 sends added 30 turns.

## Machine and versions

- AMD EPYC 7401P (24 cores, 48 threads, 2.0 GHz), 125 GB RAM, Linux 7.0.0-43, headless.
- hirsel-ui: release build of `examples/chat_bench` (11.5 MB binary, statically holding the
  runtime); a development build of the Hirsel toolchain (`min_hirsel` 0.4.4).
- gpuix: commit `162e372`, release build with `test-support` (53.9 MB addon), React 19.2.4
  production build, bun 1.4.5 for the scroll script and memory, node 26.5.0 for vitest.

## How to rerun

hirsel-ui side, from the repository root:

```
CORES=0-3 RUNS=5 examples/chat_bench/run.sh
```

It builds `out/chat_bench`, runs `mount` (1, 1,000 and 10,000 turns, each in a fresh process
under `/usr/bin/time`), `frames` (1,000 and 10,000) and `infinite 1000`, and writes every line
to `out/chat_bench_raw.txt` and the medians to `out/chat_bench_report.txt`. Lines are
`name key=value ...` with times in microseconds; `.a11y` runs build the accessibility tree in
every frame, `.plain` runs do not.

gpuix side: `examples/chat_bench/gpuix/README.md` has the build steps; then
`GPUIX_SCRATCH=<dir> examples/chat_bench/gpuix/run.sh`.

## hirsel-ui medians behind the table

From `out/chat_bench_report.txt` (microseconds; five runs):

```
chat.mount_cold turns=1 mount_us=6430 fonts_us=3116 init_us=171 first_frame_us=3139
chat.mount_cold turns=1000 mount_us=18280 fonts_us=3166 init_us=6134 first_frame_us=8912
chat.mount_cold turns=10000 mount_us=39367 fonts_us=3172 init_us=31599 first_frame_us=4389
chat.mount_warm turns=1000 mount_us=7793
chat.process turns=1 rss_kb=5848       chat.process_wall turns=1 wall_us=25226
chat.process turns=1000 rss_kb=8136    chat.process_wall turns=1000 wall_us=41044
chat.process turns=10000 rss_kb=17720  chat.process_wall turns=10000 wall_us=65355
chat.idle.a11y turns=1000 p50_us=595 p95_us=600 max_us=608
chat.idle.plain turns=1000 p50_us=593 p95_us=599 max_us=638
chat.wheel_alternating.a11y turns=1000 p50_us=1010 p95_us=1372 max_us=1381
chat.wheel_alternating.plain turns=1000 p50_us=981 p95_us=1349 max_us=1360
chat.wheel_down.a11y turns=1000 p50_us=2859 p95_us=3982 max_us=4528
chat.wheel_down.plain turns=1000 p50_us=2733 p95_us=3822 max_us=4447
chat.wheel_page.a11y turns=1000 p50_us=3850 p95_us=4930 max_us=5026
chat.sidebar_click.a11y turns=1000 p50_us=671 p95_us=904 max_us=904
chat.sidebar_animation_frame.a11y turns=1000 p50_us=1404 p95_us=1466 max_us=1535
chat.type_char.a11y turns=1000 p50_us=854 p95_us=884 max_us=1096
chat.send.a11y turns=1000 p50_us=2702 p95_us=4375 max_us=4375
chat.idle.a11y turns=10000 p50_us=595 p95_us=601 max_us=606
chat.wheel_alternating.a11y turns=10000 p50_us=1010 p95_us=1380 max_us=1417
chat.wheel_down.a11y turns=10000 p50_us=2890 p95_us=4091 max_us=4793
chat.send.a11y turns=10000 p50_us=2723 p95_us=6852 max_us=6852
infinite.idle.a11y p50_us=176 p95_us=187 max_us=198
infinite.wheel_up.a11y p50_us=3627 p95_us=9064 max_us=15217
```

The cold 1,000-turn mount varied between 15.0 and 18.6 ms across three sets of five runs
(the first frame between 5.7 and 8.9 ms); the table uses the last set.

## gpuix medians behind the table

Fresh run of `examples/chat_bench/gpuix/run.sh` on the same day (milliseconds; five runs):

```
vitest (node)  mount 263.5   idle p50/p95 7.37/8.41   highlight keystroke p50/p95 5.62/6.91
               sidebar click p50/max 65.85/75.02
bun 1,000      mount 226.8   idle p50/p95 7.26/7.44   wheel alternating p50/p95 7.51/7.79
               wheel down p50/p95/max 7.52/8.69/16.31   peak RSS 134,056 kB
bun 10,000     mount 739.1   idle p50/p95 12.67/13.66  wheel alternating p50/p95 12.92/13.34
               wheel down p50/p95/max 12.97/14.45/22.10  peak RSS 307,884 kB
bun 1          mount 137.9   peak RSS 105,228 kB
```
