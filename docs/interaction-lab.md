# Interaction lab

Use a replay to reproduce a state change. Use a frame trace to find the slow
stage on a real Mac. The two formats stay separate so a timing capture never
needs to contain what somebody typed.

## Catch a hitch

In the macOS Studio app, press **⌥⇧⌘T** just after the interaction. The recorder
freezes up to five seconds of completed polls that attempted to draw, up to 640
frames. **Studio → Interaction lab** shows the last capture. Copy the trace
there, then paste into the browser viewer. An empty capture leaves the previous
one in place. The shortcut leaves the active page and clipboard alone.

The web Studio status bar links to the viewer. To generate a standalone copy
from this checkout with Node 22 or newer, run the following command.

```sh
node tools/studio/lab.mjs report --output /tmp/interaction-lab.html
```

Open the file locally. Import a trace or paste the JSON copied from Studio.
**Slowest frame** jumps to the longest input-to-display interval. Use the
slider and arrow keys to inspect surrounding frames. **Pin baseline** keeps
the current summary when you import the next capture. Match the build profile,
hardware, refresh rate, window size and workload. Repeat runs and compare
sample counts. A high percentile from a small sample can describe a single frame.

## Record a regression

A suite supplies a factory for the compiled application, a list of scenes and
a matrix of assertions. The example in mmm is in `shell/replay/scenarios.mjs`.
The driver in `ui_test/replay.mjs` opens a new Wasm machine for each case. Its
clock advances only on a step. Each step delivers an entire event batch. Vary
boundaries with `partition`, including a shortcut and the next character in
one batch. Assert visible text, selection, focus and accessibility state at
meaningful checkpoints. Use fixed demo data and a virtual clipboard.

```sh
node tools/studio/lab.mjs check --sdk "$SDK" --scenarios "$SUITE" --output /tmp/check
npm ci --prefix tools/studio --ignore-scripts
node tools/studio/lab.mjs record --sdk "$SDK" --scenarios "$SUITE" --output /tmp/after --title Candidate
node tools/studio/lab.mjs report --run /tmp/after/run.json --baseline /tmp/before/run.json --output /tmp/compare.html
npm test --prefix tools/studio
npm run test:viewer --prefix tools/studio
```

The check command needs no browser. Record uses Playwright Core and local
Chrome to render the retained draw lists at each checkpoint. Set
`STUDIO_CHROME` to another installed Playwright Chromium channel if needed.
A failed assertion still produces a run and a nonzero exit code. Compare
runs with the same scene IDs and ordered actions. The playback rate controls
review speed. The screenshots and accessible values come from the fixture
and will be embedded in the HTML, so use only data suitable for sharing.

For the optional six-step palette example, `tools/studio/references/build.sh
/tmp/interaction` checks out pinned Rune and GPUI sources, builds the two
reference apps, and saves PNGs plus revision IDs in `/tmp/interaction/references`.
Pass that directory to `report --references`. Rune uses its headless stepper
and GPUI uses its visual test renderer. The reference panels run a small shared
Rust model with a fixed result list. Only compare settled appearance and the
sequence of query states. These images provide no native latency measurement.

## Native host integration

Opt in with `poll_traced`, consume `trace_requested` and dispatch the other
indices once in order. Call `trace_dispatch`, `trace_update` and
`trace_layout` at the corresponding boundaries. The normal presentation
path records rendering and attaches a Metal presented handler. Only call
`trace_snapshot` on an explicit request. It returns an array of rows.
The Mac Studio example wraps it in `{"format":"hirsel.frame-trace.v1","frames":[]}`
and retains the capture in memory. Apps using the existing `pump_into_root`
do not allocate a recorder.

Each row contains fifteen unsigned integers.

| Index | Meaning |
| --- | --- |
| 0 | Increasing frame number |
| 1–2 | Input count and bit mask of event kinds from the [host protocol](../hosts/PROTOCOL.md) |
| 3–4 | Earliest timed input in this poll and end of poll |
| 5–8 | End of dispatch, update, layout and CPU paint |
| 9–11 | Drawable acquired, command buffer about to submit, Metal display time |
| 12–14 | Layout nodes, painted nodes and reused fragments |

Times are microseconds relative to the start of the five-second window.
Zero means unavailable. A missing presentation may indicate a pending or
discarded drawable. Only complete input, submit and display times contribute
to latency percentiles. Several inputs can share one frame. Text input,
key codes, pointer coordinates, window titles and pixels are absent.
Dispatch can include a layout needed to route the next input. Upload and
acquire also includes accessibility synchronization. Presentation includes
GPU execution and the wait for display. It cannot isolate GPU execution time.

```sh
node tools/studio/lab.mjs trace --trace "$CAPTURE" --output /tmp/frames.perfetto.json
HIRSEL=hirsel ui_host_darwin/native/test-trace.sh > /tmp/metal-smoke.json
```

The exported file contains a time interval per observed phase for Perfetto.
The smoke test checks AppKit timestamps, a shortcut, the bounded buffer and
Metal callbacks using synthetic events in its own process. It is a host test.
Use the application itself for an end-to-end recording.
