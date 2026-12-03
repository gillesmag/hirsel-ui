# hirsel-ui

Cross-platform, custom-rendered UI framework written in Hirsel for Linux (Wayland + Vulkan 1.3), macOS (AppKit + Metal), and Fuchsia (Flatland + Vulkan/Sysmem2).

![Hirsel Studio workbench rendered by hirsel-ui](docs/workbench.png)

## Architecture

Every platform shares the same pure-Hirsel UI engine (`authority: []`), flat 128-byte (`32 x u32`) uber-quad instance stream, and Windfoil quadratic Bezier outline store. Platform hosts sit behind thin `FFI-3`/`FFI-5`/`FFI-7` C shims split across `thread: Initial` (windowing and events) and `thread: Any` (GPU submission and cross-thread wakeups).

## Packages

- **`ui_text`** (pure Hirsel, `authority: []`): TrueType/SFNT parser (`head`, `hhea`, `maxp`, `hmtx`, `cmap` 4/12, `loca`, `glyf` simple + compound, `kern` format 0, OpenType `GPOS` pair kerning, and `GSUB` `liga` ligatures), font fallback chains, Windfoil 8-band quadratic Bezier outline store (`Rgba32Uint` texels), built-in resolution-independent vector icons, single-paragraph `layout_rich_text` styled spans with underline runs, word wrapping, `TextEdit` buffer (word jumps, undo, clipboard), and IME composition state machine.
- **`ui_core`** (pure Hirsel, `authority: []`): Xilem-style pure `View[Msg]` value trees (`BoxNode`, `TextNode`, `RichTextNode`, `TextInputNode`, `ImageNode`, `IconNode`, `ScrollNode`, `OverlayNode`, `FocusableNode`, `MemoNode`), SoA `RetainedTree` arena (`OWN-9` split fields + `std.bitset.BitSet` dirty masks), 2-phase cooperative layout (Flexbox, `FlexWrap`, equal-column `GridCols`, 4-slot `MeasureCache` with cache-purity verification, physical-pixel snapping), `ImageStore` with RFC 1950/1951 PNG decoding via `std.flate`, AccessKit-style `A11yTree`, deterministic `SpringState` animation loop, `ui_core.fps` frame-rate meter overlay (`Ctrl+F` / `Cmd+F`), two-tier `Hitbox` hit-testing, automatic `CursorStyle` (`SigSetCursor`) resolution, pointer-capture `Draggable` (`SigPointerDrag` / `SigPointerDragEnd`) gestures, focus-path `Keymap` bubbling, 8-lane `Simd[f32, 8]` `BoundsTree` batching, opaque interior/edge splitting, 3-fragment paint caching, frosted-glass `KIND_BACKDROP_BLUR`, and offscreen `KIND_LAYER`/`KIND_LAYER_END` group opacity.
- **`ui_widgets`** (pure Hirsel, `authority: []`): Dark and light `Theme` design tokens, O(visible) `virtual_list` (handles 10,000+ rows in constant arena size), interactive multi-line `TextArea` (keyboard + mouse click positioning), draggable `split_pane_draggable`, `slider`, `scrollbar_v`, `checkbox`, `toggle_switch`, `select_dropdown`, `tooltip`, `modal_dialog`, `tab_pill`, `icon_button`, `progress_bar`, `badge`, and dividers.
- **`ui_test`** (pure Hirsel, `authority: []`): Scalar CPU reference rasterizer over the exact `Instance` + `OutlineStore` + `ImageStore` buffers (including separable `KIND_BACKDROP_BLUR` and `KIND_LAYER` compositing), per-pixel `owners` provenance, RGBA8 PNG encoder, visual `diff_heatmap`, semantic `TestHarness` queries (`find_by_role`, `find_by_label`, `click_label`, `click_role`), virtual clock support, and `motion_gate` snap checks.
- **`ui_host_linux`** (`FFI-3`/`FFI-5`/`FFI-7`): Wayland (`wl_compositor`, `wl_subcompositor`, `xdg_wm_base`, `wp_fractional_scale_manager_v1`, `wl_data_device` clipboard, `zwp_text_input_v3` IME, `wp_cursor_shape_v1`, `zxdg_decoration_manager_v1`) + XKB (key repeat, multi-click, edge resize and move for app-drawn title bars) + `eventfd` on `thread: Initial`, paired with multi-pass Vulkan 1.3 dynamic rendering (real GPU `BackdropBlur` + `KIND_LAYER` offscreen targets, live swapchain, and headless `render_offscreen_rgba` readback) + `eventfd` `wake_pump` on `thread: Any`.
- **`ui_host_darwin`** (`FFI-3`/`FFI-5`/`FFI-7`): AppKit (`objc_allocateClassPair` under `hdarw_`, zero `__objc_classlist`, `CADisplayLink`, `CALayer` sublayers, live-resize transaction presentation, main menu, full-size content view with traffic-light insets) on `thread: Initial`, paired with Metal (`shaders/uber.metal`) + `NSEvent` wake on `thread: Any`.
- **`ui_host_fuchsia`** (`FFI-3`/`FFI-5`/`FFI-7`): Flatland/Flatland2 + `zx_port_wait` + release-fence tracking on `thread: Initial`, paired with Sysmem2 + `VK_FUCHSIA_buffer_collection` + `zx_port_queue` on `thread: Any`.
- **`ui_host_web`**: The same events as typed values (`protocol.hirsel`) and a browser shim (`web/host.js`) for a Wasm build.
- **`examples/workbench`** & **`examples/workbench_darwin`**: Hirsel Studio desktop inspector sharing `examples/workbench/app.hirsel` across Linux (Wayland + Vulkan with automatic headless 2x HiDPI PNG output) and macOS (AppKit + Metal).
  The workbench inspects its own UI: three live tabs (Overview with an editable code panel and a 10,000-row virtual list, Scene Tree, Pass Metrics), light and dark themes, spring animations, a draggable divider, slider and scrollbars, a frosted Run Suite dialog, and a layout that follows the window. On macOS it draws on demand and sleeps when idle; the Linux entry renders the same view without the per-frame glue (`animate`, `sync_from_root`, `snapshot`).
- **`examples/demo_linux`** & **`examples/demo_darwin`**: Native counter demos on Linux and macOS.
- **`examples/gpu_diff`**: Differential Vulkan-vs-CPU golden test harness rendering every scene primitive (including `BackdropBlur` and `KIND_LAYER`) through both `ui_test.raster` and `ui_host_linux.host.render_offscreen_rgba`, emitting visual diff heatmaps.
- **`examples/gpu_diff_darwin`**: The same golden scene (`examples/gpu_diff/scene.hirsel`) through Metal: `ui_host_darwin.host.render_offscreen_rgba` renders offscreen and reads the pixels back for comparison with `ui_test.raster`. `hirsel build examples/gpu_diff_darwin -o target/gpu_diff_darwin && ./target/gpu_diff_darwin` writes `out/gpu_diff_{cpu,gpu,heatmap}.png` and `out/gpu_diff_status.txt`, and fails below 99% pixel parity (currently 99.79%, 102 of 49,152 pixels differ).
- **`examples/bench`**: Cross-platform pure-Hirsel stress benchmark suite measuring tree diff + `MemoNode`, 10,000-row `virtual_list` scrolling, 1,000-glyph `RichText` shaping, SIMD `BoundsTree` batching, and 120 Hz spring stepping.

## Shaders and host protocol

- `shaders/uber.vert`, `shaders/uber.frag`, `shaders/post.vert`, `shaders/post.frag` (plus compiled `.spv` binaries): Vulkan 1.3 GLSL 450 uber-quad and multi-pass blur/layer post-process shaders (`./shaders/build.sh` compiles via `naga`).
- `shaders/uber.metal`: Metal early-Z opaque pre-pass, alpha pass, SDF shapes, image sampler, Windfoil band evaluator, and `vs_post`/`fs_post` multi-pass blur/layer shaders.
- `hosts/PROTOCOL.md`: Two-module `Initial`/`Any` `FFI-7` split and 8-word scalar event ring specification.

## Benchmarks

Measured with `hirsel build --release -o out/bench examples/bench && ./out/bench` on Linux x86_64:

| Workload | Result |
| --- | --- |
| 1,200-node grid incremental update (`MemoNode` skip) | 145 us/frame (13.1 ms initial build) |
| 10,000-row `virtual_list` (120-frame scroll sweep) | 171 us/frame, 44 peak live arena nodes |
| `RichText` shaping + wrapping (1,040 glyphs) | 386 us |
| `Simd[f32, 8]` `BoundsTree` (2,000 instances) | 1,656 us |
| 50 concurrent springs x 240 frames at 120 Hz | 71 us total (0.30 us/frame) |

## Commands

Run all deterministic workspace tests (100% cached on repeat runs):

```bash
hirsel test --workspace .
```

Compile SPIR-V shaders (requires `naga-cli` or `glslc`):

```bash
./shaders/build.sh
```

Rebuild and verify the Linux FFI-3 native archives and run the Linux workbench (opens a Wayland + Vulkan window when available, or writes `out/workbench.png` headlessly):

```bash
./ui_host_linux/native/build.sh
hirsel check ui_host_linux
hirsel build --release -o out/workbench examples/workbench
./out/workbench
```

Build and admit the macOS native host archives and run the macOS demos:

```bash
./ui_host_darwin/native/build.sh
hirsel check ui_host_darwin
hirsel build examples/demo_darwin -o target/demo_darwin
./target/demo_darwin
hirsel build examples/workbench_darwin -o target/workbench_darwin
./target/workbench_darwin
```

## Platform bring-up

- **Linux**: Tested on x86_64 Linux with Clang + `naga-cli`. Live presentation uses a Wayland compositor and a Vulkan 1.3 ICD (such as Mesa RADV, ANV, or lavapipe).
- **macOS**: Tested on Apple Silicon with Xcode Command Line Tools (`./ui_host_darwin/native/build.sh`).
- **Fuchsia**: Point `FUCHSIA_SDK` at the Fuchsia SDK sysroot, run `./ui_host_fuchsia/native/build.sh`, then `hirsel check ui_host_fuchsia`.
