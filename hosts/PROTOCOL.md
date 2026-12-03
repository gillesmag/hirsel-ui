# Host FFI protocol (`FFI-5` / `FFI-7`)

The native hosts (`ui_host_darwin`, `ui_host_linux`) implement the same two-module split required by Hirsel `FFI-7`. `ui_host_fuchsia` has the same shape but is a skeleton: it writes no FIDL message yet, so what this file says about Fuchsia is the plan, not what runs. The web host has no FFI and no event ring; see the end of the next section.

1. **`window` module (`thread: Some(Initial)`)**
   - Owns the OS main-thread event loop, window handles, IME mirror, clipboard, cursors, and native compositor layers (`CALayer`, `wl_subsurface`, Flatland `TransformId`).
   - All native OS callbacks stay strictly inside the static `.a` archive and push POD records into an internal ring buffer. Zero callbacks ever enter Hirsel (`FFI-1` / `R5`).
   - Exposes a bounded-timeout `waits` `poll_events(cap, win, timeout_ms, mut ring_out) -> u32` call that blocks until an OS event, display-link tick, wake signal, or `timeout_ms`, then copies ready event records into `ring_out` (fixed 8-word = 32-byte records) and returns how many it wrote. IME text does not travel in the records: after an `ImePreedit` or `ImeCommit` record the host reads it with `ime_take_text`.
   - Takes window operations through `window_command(cap, win, command)` and `set_min_size(cap, win, width, height)` (Linux and macOS).

2. **`gpu` module (`thread: Some(Any)`)**
   - Encodes Metal (`.metallib`) or Vulkan 1.3 (`SPIR-V`) commands from `ui_core`'s flat `instances: List[u32]` (128 B = `32 x u32` per instance), `outlines: List[u32]` (Windfoil `Rgba32Uint` bands), and `layers: List[u32]` via zero-copy immutable `FFI-5` scalar list loans.
   - Exposes a non-blocking `wake_pump(g) -> i32` (`dispatch_async` to main queue on macOS, `eventfd`/`pipe` write on Linux, `zx_port_queue` on Fuchsia) so background Hirsel tasks wake a sleeping `Initial` pump without serializing behind the `Initial` lane.
   - Shares native surface state (`CAMetalLayer*`, `(wl_display*, wl_surface*)`, Flatland Sysmem2 buffer collection) with the `Initial` archive via prefixed archive symbols under an archive-owned lock (handles never cross Hirsel interfaces under `FFI-6`).

## 8-word (`32 B`) scalar event record

Word `0` is the tag, words `1`..`4` are `a0`..`a3`, words `5`..`7` are zero. Positions and sizes are logical pixels with the origin at the top left of the content. The web host (`ui_host_web/protocol.hirsel`) carries the same events as typed `WebEvent` values, with the same key codes, buttons, modifier bits and click counts. It has no FrameTick, CloseRequest, Focus or WindowState event, its resize carries the scale factor, its IME events carry their text, and clipboard text arrives as an `EvPaste` event.

| Tag | Event | `a0` | `a1` | `a2` | `a3` |
|---|---|---|---|---|---|
| `1` | PointerMove | `x` (`f32` bits) | `y` | | |
| `2` | PointerDown | `x` | `y` | button | modifiers in the low byte, click count from bit 8 |
| `3` | PointerUp | `x` | `y` | button | modifiers |
| `4` | PointerWheel | `x` | `y` | `dx` (`f32` bits) | `dy` |
| `5` | PointerLeave | | | | |
| `6` | KeyDown | text codepoint, or `0` | key code | modifiers | |
| `7` | KeyUp | | key code | modifiers | |
| `8` | Resize | width (`u32`) | height | | |
| `9` | Scale | scale factor times 120 (`u32`) | | | |
| `10` | FrameTick | | | | |
| `11` | CloseRequest | | | | |
| `12` | Focus | `1` when the window gains keyboard focus, `0` when it loses it | | | |
| `13` | ImePreedit | | cursor start | cursor end | |
| `14` | ImeCommit | | | | |
| `15` | WindowState | state bits | leading inset (`f32` bits) | trailing inset | title bar height |

- **Buttons**: `0` primary, `1` secondary, `2` middle. Other buttons are not reported.
- **Modifiers**: `1` Shift, `2` Control, `4` Alt/Option, `8` Super/Command.
- **Click count**: `1` for a single press, `2` for a double click, and so on. The host counts, with the system's own timing where it has one.
- **Wheel**: `ui_core` moves content by the delta, so a positive `dy` moves content down. One wheel notch is about 48 pixels on Linux; macOS passes the system's scroll deltas through.
- **Text**: KeyDown carries a codepoint only for a printable key pressed without Control or Super/Command.
- **Key codes** (`ui_core.root.KEY_*`): a key that types a printable ASCII character has that character's code, letters in upper case (`KEY_A` = 65). Backspace 8, Tab 9, Enter 13, Escape 27, Space 32, Delete 127. Page Up `0x121`, Page Down `0x122`, End `0x123`, Home `0x124`, Left `0x125`, Up `0x126`, Right `0x127`, Down `0x128`. Any other key is `0x1000` plus the platform's own code for it.
- **WindowState bits** (`ui_core.window.STATE_*`): `1` maximized (zoomed on macOS), `2` fullscreen, `4` the system draws the title bar. The insets and height describe the room the system's window buttons take inside an app-drawn title bar (the macOS traffic lights); they are zero elsewhere.

## Window commands (`ui_core.window.CMD_*`)

| Command | Meaning |
|---|---|
| `1` | Minimize |
| `2` | Toggle maximize (zoom on macOS) |
| `3` / `4` | Enter / exit fullscreen |
| `5` | Begin an interactive move from the last primary press |
| `6` | Show the system window menu at the pointer (Linux; ignored on macOS) |
| `7` / `8` | App-drawn title bar on / off. Linux asks the compositor through `xdg-decoration` and reports what it granted in WindowState; macOS extends the content under a transparent title bar and keeps the traffic lights |
| `9` | Double click on an app-drawn title bar: toggle maximize on Linux, the user's System Settings choice on macOS |

An app marks its title bar with the `WindowDrag` style; `ui_core` then emits `SigWindowDrag`, and each host's `handle_host_signal` sends command `5` or `9`.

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
