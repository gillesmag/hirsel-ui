# hirsel-ui

Cross-platform, custom-rendered UI framework written in Hirsel for Linux (Wayland + Vulkan 1.3), macOS (AppKit + Metal), and Fuchsia (Flatland + Vulkan/Sysmem2).

## Packages

- **`ui_text`** (pure Hirsel, `authority: []`): SFNT/TrueType parser (`head`, `hhea`, `maxp`, `hmtx`, `cmap` 4/12, `loca`, `glyf` simple + compound, `kern` format 0), Windfoil xy-monotone quadratic Bezier band encoder (`Rgba32Uint` outline store), shaper, word wrapper with `BrushIndex` runs, `TextEdit` buffer, and IME composition state machine.
- **`ui_core`** (pure Hirsel, `authority: []`): Xilem-style pure `View[Msg]` value trees (including `MemoNode` O(1) subtree skip) diffing into a retained SoA `RenderRoot` arena (`OWN-9` split fields + `std.bitset.BitSet` dirty masks), 2-phase cooperative Flexbox layout with 4-slot `MeasureCache`, between-prepaint-and-paint two-tier `Hitbox` hit-testing, contextual focus-path `Keymap`, sub-stepped analytic `SpringState`, 128-byte scalar `Instance` uber-quad stream (`32 x u32`), 8-lane `Simd[f32, 8]` `BoundsTree` batching, CPU opaque interior/edge splitting, 3-fragment paint caching, and `VisualLayerPlan` for native compositor sublayers.
- **`ui_core.fps`**: `FpsMeter` and a small top-right overlay pill (`fps.overlay`); the host loop feeds it a monotonic timestamp per presented frame. `demo_darwin` and `workbench_darwin` toggle it with Ctrl+F or Cmd+F.
- **`ui_test`** (pure Hirsel, `authority: []`): Scalar CPU reference rasterizer over the exact `Instance` + `OutlineStore` `List[u32]` buffers, per-pixel `owners` provenance, pure-Hirsel RGBA8 PNG encoder (`std.flate` + `std.crc32`), `TestHarness`, and `motion_gate` snap detector.
- **`ui_host_linux`** (`FFI-3`/`FFI-5`/`FFI-7`): Wayland (`wl_compositor`, `wl_subcompositor`, `xdg_wm_base`, `wp_fractional_scale_manager_v1`) + XKB + `eventfd` pump on `thread: Initial`, paired with Vulkan 1.3 + `eventfd` `wake_pump` on `thread: Any`.
- **`ui_host_darwin`** (`FFI-3`/`FFI-5`/`FFI-7`): AppKit (`objc_allocateClassPair` under `hdarw_`, zero `__objc_classlist`, `CADisplayLink` via `[NSView displayLinkWithTarget:selector:]`, `CALayer` sublayers) on `thread: Initial`, paired with a Metal renderer (early-Z opaque pre-pass + premultiplied alpha pass over `shaders/uber.metal`, compiled at start-up from a copy embedded in the archive) + an `NSEvent` pump wake on `thread: Any`.
- **`ui_host_fuchsia`** (`FFI-3`/`FFI-5`/`FFI-7`): Flatland / Flatland2 + `zx_port_wait` + off-by-one release-fence tracking on `thread: Initial`, paired with Sysmem2 + `VK_FUCHSIA_buffer_collection` (plus linear VMO `zx_cache_flush` fallback) + `zx_port_queue` on `thread: Any`.
- **`examples/demo_linux`**: Native Linux desktop counter app demonstrating `View[AppMsg]`, `RenderRoot`, and `ui_host_linux`.
- **`examples/demo_darwin`**: The same counter app on `ui_host_darwin` (AppKit window, Metal renderer) plus a text field and a layout that follows the window size, with text from the system `Arial.ttf` through a read-only `Dir` grant. Needs a Hirsel toolchain whose runtime runs `thread: Initial` calls on the main thread.
- **`examples/workbench_darwin`**: The Hirsel Studio workbench on `ui_host_darwin`. It reuses the view in `examples/workbench/app.hirsel`; `examples/workbench/main.hirsel` is the Linux entry.

## Shaders and host protocol

- `shaders/uber.metal`: Metal early-Z opaque pre-pass + alpha pass + Windfoil band evaluator.
- `shaders/uber.vert`, `shaders/uber.frag`: Vulkan 1.3 GLSL 450 shaders shared by Linux and Fuchsia.
- `hosts/PROTOCOL.md`: Two-module `Initial`/`Any` `FFI-7` split and 8-word scalar event ring specification.

## Commands

Run all pure-Hirsel tests (100% deterministic, cached pass reuse):

```bash
hirsel test --workspace .
```

Build and admit the Linux native host archives and link the desktop demo:

```bash
./ui_host_linux/native/build.sh
hirsel check ui_host_linux
hirsel build examples/demo_linux
```

Build and admit the macOS native host archives (needs the toolchain's Darwin foreign kit) and link the desktop demo:

```bash
./ui_host_darwin/native/build.sh
hirsel check ui_host_darwin
hirsel build examples/demo_darwin -o target/demo_darwin
./target/demo_darwin
hirsel build examples/workbench_darwin -o target/workbench_darwin
./target/workbench_darwin
```
