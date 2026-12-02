# Host FFI protocol (`FFI-5` / `FFI-7`)

Every OS host (`ui_host_darwin`, `ui_host_linux`, `ui_host_fuchsia`) implements the same two-module split required by Hirsel `FFI-7`:

1. **`window` module (`thread: Some(Initial)`)**
   - Owns the OS main-thread event loop, window handles, IME mirror, clipboard, cursors, and native compositor layers (`CALayer`, `wl_subsurface`, Flatland `TransformId`).
   - All native OS callbacks stay strictly inside the static `.a` archive and push POD records into an internal ring buffer. Zero callbacks ever enter Hirsel (`FFI-1` / `R5`).
   - Exposes a bounded-timeout `waits` `pump(w, timeout_ns, mut events_u32, mut text_u8) -> u64` call that blocks until an OS event, display-link tick, `wake_pump()` signal, or `timeout_ns`, then copies ready event records into `events_u32` (fixed 8-word = 32-byte records) and UTF-8 text payloads into `text_u8`.

2. **`gpu` module (`thread: Some(Any)`)**
   - Encodes Metal (`.metallib`) or Vulkan 1.3 (`SPIR-V`) commands from `ui_core`'s flat `instances: List[u32]` (128 B = `32 x u32` per instance), `outlines: List[u32]` (Windfoil `Rgba32Uint` bands), and `layers: List[u32]` via zero-copy immutable `FFI-5` scalar list loans.
   - Exposes a non-blocking `wake_pump(g) -> i32` (`dispatch_async` to main queue on macOS, `eventfd`/`pipe` write on Linux, `zx_port_queue` on Fuchsia) so background Hirsel tasks wake a sleeping `Initial` pump without serializing behind the `Initial` lane.
   - Shares native surface state (`CAMetalLayer*`, `(wl_display*, wl_surface*)`, Flatland Sysmem2 buffer collection) with the `Initial` archive via prefixed archive symbols under an archive-owned lock (handles never cross Hirsel interfaces under `FFI-6`).

## 8-word (`32 B`) scalar event record (`events_u32`)

| Word | Field | Meaning |
|---|---|---|
| `0` | `tag` | `1`=Resize, `2`=Close, `3`=PointerMove, `4`=PointerDown, `5`=PointerUp, `6`=PointerWheel, `7`=PointerLeave, `8`=KeyDown, `9`=KeyUp, `10`=ImePreedit, `11`=ImeCommit, `12`=FrameTick, `13`=FocusChanged, `14`=AppearanceChanged |
| `1` | `window_id` | Window ordinal |
| `2` | `a0` | `f32` bits (`x`, `width`, `dx`) or `u32` (`codepoint`, `focused`, `dark_mode`) |
| `3` | `a1` | `f32` bits (`y`, `height`, `dy`) or `u32` (`key_code`, `button`) |
| `4` | `a2` | `f32` bits (`scale_factor`, `dt_sec`) or `u32` (`mods`) |
| `5` | `text_off` | Byte offset into `text_u8` for `ImePreedit` / `ImeCommit` |
| `6` | `text_len` | Byte length in `text_u8` |
| `7` | `timestamp_lo` | Low 32 bits of monotonic ns |

## System library declarations per target (`FFI-3`)

- **macOS (`aarch64-apple-darwin`, floor 26.0):**
  - `window` (`Initial`): `["AppKit", "CoreFoundation", "CoreGraphics", "Foundation", "QuartzCore", "objc"]` (dynamic `objc_allocateClassPair`, `-fno-objc-msgsend-selector-stubs`, `-fno-autolink`, `CADisplayLink` via `[nsView displayLinkWithTarget:selector:]`).
  - `gpu` (`Any`): `["Foundation", "Metal", "QuartzCore", "objc"]`.
- **Linux (`x86_64-unknown-linux-gnu`, `aarch64-unknown-linux-gnu`):**
  - `window` (`Initial`): `["wayland-client", "xkbcommon"]` (static `wayland-scanner` tables localized to satisfy `FFI-3` prefix check).
  - `gpu` (`Any`): `["vulkan"]` (`libvulkan.so.1` >= 1.3.239).
- **Fuchsia (`x86_64-unknown-fuchsia`, `aarch64-unknown-fuchsia`, on `fuchsia-ui-ffi` branch):**
  - `window` (`Initial`): `["zircon", "fdio"]` (static FIDL wire v2 over `zx_port_wait`; `input3.Keyboard` replaces `xkbcommon`).
  - `gpu` (`Any`): `["zircon", "fdio", "vulkan"]` (`libvulkan.so` with no `.1` suffix; Sysmem2 + `VK_FUCHSIA_buffer_collection` + `VK_EXT_queue_family_foreign` + `VK_FUCHSIA_external_semaphore`, plus CPU linear VMO + `zx_cache_flush` fallback).
