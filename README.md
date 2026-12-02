# hirsel-ui

Cross-platform, custom-rendered UI framework written in Hirsel.

## Architecture

- **`ui_text`** (pure Hirsel): TrueType/OpenType parser, Windfoil xy-monotone quadratic Bezier band encoder (`Rgba32Uint` outline store), shaper, line breaker with `BrushIndex` runs, `TextEdit` buffer, and IME composition state machine.
- **`ui_core`** (pure Hirsel): Xilem-style pure `View[Msg]` value trees diffing into a retained SoA `RenderRoot` arena, 2-phase Flexbox layout with debug `MeasurementCache` verification, between-prepaint-and-paint two-tier `Hitbox` hit-testing, `DispatchTree` keymaps, retained `MotionScene`, 128-byte scalar `Instance` uber-quad stream, `Simd[f32, 8]` `BoundsTree` batching, and `VisualLayerPlan` for native compositor layers (`CALayer`, `wl_subsurface`, Fuchsia Flatland).
- **`ui_test`** (pure Hirsel): Scalar CPU reference rasterizer over the exact `Instance` + `OutlineStore` `List[u32]` buffers, per-pixel provenance, pure-Hirsel PNG encoder, virtual-clock `TestHarness`, pass `Recorder`, and `motion_gate`.
- **`ui_host_{linux,darwin,fuchsia}`** (thin native `FFI-5`/`FFI-7` archives, Phase 3+): `Initial`-thread window/input pump paired with an `Any`-thread direct Metal or Vulkan 1.3 renderer and non-blocking `wake_pump`.
