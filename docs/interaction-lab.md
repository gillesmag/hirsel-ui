# Interaction lab

Use a replay to reproduce a state change. Use a frame trace to find the slow
stage on a real Mac. The two formats stay separate so a timing capture never
needs to contain what somebody typed.

## Catch a hitch

In Studio on macOS, use **⌥⇧⌘T** to capture the last five seconds when an
interaction feels wrong. Use **⌃⇧⌘T** to retrieve the latest frame that took
more than 50 ms, even if it happened minutes ago. Each capture holds up to
640 frames. The provisional threshold starts at the earliest timed input,
or at poll return for a frame with no timed input. Time spent asleep in the
event pump is excluded for those frames.

The recorder keeps one rolling history and one frozen history per traced
window. A later hitch replaces the frozen one. Closing the window discards
both. Only an explicit shortcut serializes a capture. Neither shortcut
changes the active page or clipboard. **Studio → Interaction lab** shows the
last retrieved capture. Copy it there, then paste it into the browser viewer.
An empty capture leaves the previous one in place.

The web Studio status bar links to the viewer. To generate a standalone copy
from this checkout with Node 22 or newer, run the following command.

```sh
node tools/studio/lab.mjs report --output /tmp/interaction-lab.html
```

Open the file locally. Import a trace or paste the JSON copied from Studio.
A frozen trace opens at the triggering frame. **Jump to hitch** returns there.
**Slowest frame** jumps to the longest confirmed input-to-display interval. Use the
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

## Check an interaction against a performance budget

Use a separate budget for each workload, presentation mode and display
profile. Pass one array of decoded frames per round. Select the input
frames that belong to the workload, excluding setup and teardown. Check
the expected frame count, mode and hardware profile before comparing.

```js
import { measureInteraction, checkBudget } from './tools/studio/performance.mjs';

const measurement = measureInteraction(rounds, f => f.input && (f.mask & 64));
const checks = checkBudget(measurement, {
  p50:42000, p95:60000, gap95:70000, allGap95:70000,
  coverage:97.5, roundCoverage:95
});
for (const check of checks.filter(c => !c.pass)) console.error(check);
if (checks.some(c => !c.pass)) process.exitCode = 1;
```

The example limits are illustrative. Time limits are inclusive maxima
in microseconds. The median and p95 use confirmed inputs. Both gaps
measure p95 in presentation order within each round. The first uses
confirmed inputs and the second also includes intervening animation
frames. Nearest ranks use the pooled observations. Missing timing data
fails its check. Coverage is the minimum percentage of measured inputs
with confirmed presentations, both pooled and in the weakest round.
Each check reports the observed value, limit and units. When possible
it identifies the one-based round and trace frame at the percentile,
or the first missing presentation in the weakest round.

## Native host integration

Opt in with `poll_traced`, consume `trace_requested` and `hitch_requested`,
and dispatch the other indices once in order. Call `trace_detail` when
switching between `TRACE_ROUTING`, `TRACE_ACTIONS`, `TRACE_RECONCILE` and
`TRACE_HOST`. Call `trace_dispatch`, `trace_update` and `trace_layout` at the
corresponding boundaries. The normal presentation path attaches Metal
callbacks. Only request `trace_snapshot` or `hitch_snapshot` in response to
the user's shortcut. Both return arrays of rows. The Mac Studio example
wraps them in `{"format":"hirsel.frame-trace.v4","frames":[]}`. Apps using
`pump_into_root` do not allocate a recorder.

Each v4 row contains 36 unsigned integers. Readers also accept v3 files
with 33 columns, v2 with 32 columns and v1 with the first 15 columns.

| Index | Meaning |
| --- | --- |
| 0 | Increasing frame number |
| 1–2 | Input count and bit mask of event kinds from the [host protocol](../hosts/PROTOCOL.md) |
| 3–4 | Earliest timed input in this poll and end of poll |
| 5–8 | End of dispatch, update, layout and CPU paint |
| 9–11 | Return from drawable acquisition, command buffer about to submit, Metal display time |
| 12–14 | Layout nodes, painted nodes and reused fragments |
| 15 | Arrival of the scheduled callback |
| 16–17 | GPU start and end reported by the completed command buffer |
| 18–19 | Start and end of kernel scheduling |
| 20 | Submitted commands awaiting a completion callback, including this one |
| 21 | Start of drawable acquisition, after uploads and accessibility sync |
| 22–23 | Recent display-link period and nominal minimum screen period in µs |
| 24–27 | Total µs in event routing, actions and focus, mid-poll layout, host signals |
| 28–30 | Longest dispatch step's start, duration in µs and kind (1–4 in the same order, 0 if absent) |
| 31 | Trigger on final frozen row (1 crossed by CPU, 2 crossed by presentation, 0 otherwise) |
| 32 | Metal presentation mode at submission (0 unavailable, 1 standard, 2 low latency, 3 synchronized resize) |
| 33 | Time the CPU returned from `waitUntilScheduled` for a resize transaction |
| 34 | Time the Metal presentation callback arrived |
| 35 | Presentation result (0 no submission, 1 awaiting callback, 2 timestamp reported, 3 callback without a presentation time) |

Standard uses display synchronization. An app can call
`ui_host_darwin.host.set_low_latency(window, true)` on its initial thread
to disable it for that window. Pass `false` to restore it. Check the returned
boolean before updating the control. This setting can reduce display wait
and can also cause tearing. During live resizing the host temporarily
synchronizes the layer and presents inside the AppKit transaction. It applies
the latest requested mode after handing off the final drawable.

During live resize, layout and hit testing follow every geometry change.
The Metal layer keeps a surface anchored at the upper left to avoid retiring
a drawable before display. The extra space in either dimension is bounded
by 256 points and one quarter of the visible dimension. A screen scale
change or the end of tracking returns to an exact fit. The final adjustment
carries no input timestamp.

In a traced loop, `ui_host_darwin.host.input_pending(window, limit_us)`
checks whether the most recent submission carried input and still awaits its
presentation callback. Use this query only for optional animation updates.
Always handle new input and required redraws immediately. The query returns
false once the specified time since submission has elapsed, even if the
window is occluded.

A timed resize event (mask 256) starts at its geometry notification.
Startup geometry without a timestamp is excluded. The mode on an earlier
trace is unknown. The viewer and Perfetto export keep that distinction.

Timestamps are microseconds from the start of the five-second window.
A zero timestamp means unavailable. Older traces cannot distinguish a
pending callback from one that returned zero. In v4, check column 35 for
that distinction. The callback arrival and the wait for scheduling are
diagnostics and can overlap other phases. Only complete input, submit and
display times contribute to latency percentiles. Several inputs can share one frame. Text input, key codes, pointer
coordinates, window titles and pixels are absent.

**GPU queue** spans commit to GPU start. **GPU execution** and **Display wait**
run from GPU start to end and from GPU end to Metal's reported presentation.
These three intervals partition the time after submission. A scheduled callback
can arrive late and driver work can overlap other phases, so neither is added
to those intervals. Without usable GPU timestamps, the viewer shows a single
**Presentation** interval. **Older frames awaiting display** counts only
earlier commits with a confirmed presentation after this commit.

A display-link sample is the target timestamp minus the preceding timestamp.
The host reuses it for at most 250 ms. Activity on a paused link can request
a single sample without scheduling another app frame. The nominal period is
shown separately when a recent sample is unavailable. Neither value measures
physical scanout. The longest dispatch step has its own Perfetto track. The
four totals appear as arguments on Dispatch because they can span several
events in one poll.

```sh
node tools/studio/lab.mjs trace --trace "$CAPTURE" --output /tmp/frames.perfetto.json
HIRSEL=hirsel ui_host_darwin/native/test-trace.sh > /tmp/metal-smoke.json
```

To open an individual frame, append `#frame=42` to the URL of an offline
report with an embedded trace. Use the frame number in column 0.
Reports without a matching frame keep their usual starting selection.

The exported file contains a time interval per observed phase for Perfetto.
The smoke test checks AppKit timestamps, a shortcut, the bounded buffer and
Metal callbacks using synthetic events in its own process. It is a host test.
Use the application itself for an end-to-end recording.
