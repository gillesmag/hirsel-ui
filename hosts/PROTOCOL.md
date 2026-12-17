# Host FFI protocol (`FFI-5` / `FFI-7`)

The native hosts (`ui_host_darwin`, `ui_host_linux`) separate window and GPU operations under Hirsel `FFI-7`. macOS also has independent text and document modules. See the [macOS app guide](../docs/macos.md) for the public API. The Fuchsia entries below describe a planned host. The web host uses typed events without FFI.

1. **`window` module (`thread: Some(Initial)`)**
   - Owns the OS main-thread event loop, window handles, IME mirror, clipboard, cursors, and native compositor layers (`CALayer`, `wl_subsurface`, Flatland `TransformId`).
   - All native OS callbacks stay strictly inside the static `.a` archive and push POD records into an internal ring buffer. Zero callbacks ever enter Hirsel (`FFI-1` / `R5`).
   - Exposes a bounded-timeout `waits` `poll_events(cap, win, timeout_ms, mut ring_out) -> u32` call that waits for OS events, display ticks or a wake, then returns the number of fixed 8-word records copied. macOS reads IME strings with `event_payload`. Linux uses `ime_take_text`.
   - Takes window operations through `window_command(cap, win, command)` and `set_min_size(cap, win, width, height)` (Linux and macOS).

2. **`gpu` module (`thread: Some(Any)`)**
   - Encodes Metal (`.metallib`) or Vulkan 1.3 (`SPIR-V`) commands from `ui_core`'s flat `instances: List[u32]` (128 B = `32 x u32` per instance), `outlines: List[u32]` (Windfoil `Rgba32Uint` bands), and `layers: List[u32]` via zero-copy immutable `FFI-5` scalar list loans.
   - Exposes a non-blocking `wake_pump(g) -> i32` (`dispatch_async` to main queue on macOS, `eventfd`/`pipe` write on Linux, `zx_port_queue` on Fuchsia) so background Hirsel tasks wake a sleeping `Initial` pump without serializing behind the `Initial` lane.
   - Shares native surface state (`CAMetalLayer*`, `(wl_display*, wl_surface*)`, Flatland Sysmem2 buffer collection) with the `Initial` archive via prefixed archive symbols under an archive-owned lock (handles never cross Hirsel interfaces under `FFI-6`).

## 8-word (`32 B`) scalar event record

Word `0` is the tag, words `1`..`4` are `a0`..`a3`, word `5` carries wheel modifiers. On macOS words `6` and `7` carry the low and high halves of the event uptime in microseconds, or zero when unavailable. The [interaction lab](../docs/interaction-lab.md) retains timings and event categories only. Positions and sizes are logical pixels with the origin at the top left of the content. The web host (`ui_host_web/protocol.hirsel`) carries the same events as typed `WebEvent` values, with the same key codes, buttons, modifier bits and click counts. It has no FrameTick, CloseRequest, Focus or WindowState event, its resize carries the scale factor, its IME events carry their text, and clipboard text arrives as an `EvPaste` event.

| Tag | Event | `a0` | `a1` | `a2` | `a3` |
|---|---|---|---|---|---|
| `1` | PointerMove | `x` (`f32` bits) | `y` | | |
| `2` | PointerDown | `x` | `y` | button | modifiers in the low byte, click count from bit 8 |
| `3` | PointerUp | `x` | `y` | button | modifiers |
| `4` | PointerWheel | `x` | `y` | `dx` (`f32` bits) | `dy` |
| `5` | PointerLeave | | | | |
| `6` | KeyDown | text codepoint, or `0` | key code | modifiers | auto-repeat on macOS |
| `7` | KeyUp | | key code | modifiers | |
| `8` | Resize | width (`u32`) | height | | |
| `9` | Scale | scale factor times 120 (`u32`) | | | |
| `10` | FrameTick | | | | |
| `11` | CloseRequest | macOS quit flag | macOS confirmation flag | | |
| `12` | Focus | `1` when the window gains keyboard focus, `0` when it loses it | | | |
| `13` | ImePreedit | macOS replacement flag | cursor start | cursor end | replacement start |
| `14` | ImeCommit | macOS replacement flag | | | replacement start |
| `15` | WindowState | state bits | leading inset (`f32` bits) | trailing inset | title bar height |
| `16` | NotifyClick on macOS, WakeSource for the session bus on Linux | | | | |
| `17` | NotifyPermission (macOS) | permission code | | | |
| `18` | WindowChanged | requery window info | | | |
| `19` | AppState | active | hidden | reopened | |
| `20` | SettingsChanged | requery settings and screens | | | |
| `21` | MenuAction | command id | | | |
| `22` | DialogFinished | request id | 0 cancelled, 1 files, 2 button, 3 failed | zero-based button index | |
| `23` | Drop | x | y | format | |
| `24` | Open | format | | | |
| `25` | DragOver or DragLeave | x | y | format, 0 on leave | |
| `26` | ClipboardChanged | change count low bits | change count high bits | | |
| `27` | DragFinished | 1 copied, 0 cancelled or rejected | | | |

- **Buttons**: `0` primary, `1` secondary, `2` middle. Other buttons are not reported.
- **Modifiers**: `1` Shift, `2` Control, `4` Alt/Option, `8` Super/Command.
- **Click count**: `1` for a single press, `2` for a double click, and so on. The host counts, with the system's own timing where it has one.
- **Wheel**: `ui_core` moves content by the delta, so a positive `dy` moves content down. One wheel notch is about 48 pixels on Linux; macOS passes the system's scroll deltas through.
- **Text**: KeyDown carries a codepoint only for a printable key pressed without Control or Super/Command.
- **Key codes** (`ui_core.root.KEY_*`): a key that types a printable ASCII character has that character's code, letters in upper case (`KEY_A` = 65). Backspace 8, Tab 9, Enter 13, Escape 27, Space 32, Delete 127. Page Up `0x121`, Page Down `0x122`, End `0x123`, Home `0x124`, Left `0x125`, Up `0x126`, Right `0x127`, Down `0x128`. Any other key is `0x1000` plus the platform's own code for it.
- **WindowState bits** (`ui_core.window.STATE_*`): `1` maximized (zoomed on macOS), `2` fullscreen, `4` the system draws the title bar. The insets and height describe the room the system's window buttons take inside an app-drawn title bar (the macOS traffic lights); they are zero elsewhere.

## macOS event delivery

Tags 18 through 27 and protected close requests reach the app as `SigDesktop` values. The shared pump routes AppKit events to the window that received them. `open_configured` returns the Metal layer, wake token, scale times 120 and stable window id in its four metadata words. Use `poll_events` on one live window and `drain_events` on every other window in each pass. The latter drains only its owner's queue. The GPU archive hands off a pending live-resize drawable by layer identity. Finish every window's frame before resuming the pump.

Each window holds 256 queued records. Hirsel takes up to 128 per batch. If full, the queue favors final geometry, close and sheet completions over motion and ticks. Pending payloads share a 64 MiB allowance per window. `event_payload(win, index, out)` returns the byte length for a zero-length or short output and copies only a complete payload. It uses the delivered record's zero-based index. Payloads expire on the next poll or drain **of that window**. The older sequential IME and click readers remain available.

* IME payloads are UTF-8. Cursor positions are byte offsets in the marked text. With replacement flag 1, words 4 and 5 give a half-open UTF-8 range in the committed text. AppKit queries and replacements use UTF-16 internally. `set_ime_context` mirrors the focused field and selection up to 1 MiB.
* NotifyClick payloads use `ui_core.notify.decode_click`. Open, Drop and file-sheet results use either UTF-8 text or a file list. A list is a little-endian `u32` count, then a `u32` byte length and UTF-8 bytes for each entry. Filenames can contain newlines.
* The pasteboard bits are 1 text, 2 HTML, 4 RTF, 8 PNG or convertible TIFF, 16 files, 32 URL. Drops accept 1, 16 and 32. Open accepts 16 and 32. `clipboard_prepare` returns 0 when unavailable or one plus the snapshot length. `clipboard_take` reads that same snapshot. The optional change observer never requests data.
* Control-click maps to the secondary button. A drag source requires a held primary drag in the same window. `begin_drag` accepts text, URL or encoded file paths. On success PointerLeave cancels local capture and DragFinished reports the native session's copy result.
* Permission checks target the requesting window. Notification clicks return to the posting window if it still exists. The native routing metadata is private to the current process and omitted from `decode_click`.
* Menu and sheet requests use the same length-prefixed strings. [The encoder](../ui_host_darwin/wire.hirsel) is paired with [menu](../ui_host_darwin/native/darwin_menus.h) and [sheet](../ui_host_darwin/native/darwin_panels.h) decoders. Native menu actions and sheet callbacks retain integer ids. No callback enters Hirsel.
* Only a delivered Open or Save file result publishes the selected URLs, keyed by window and request. The optional `document_native` archive retains a selected URL under a lock, then releases the lock before accessing the file. Open binds a read-only regular file descriptor. Save grants atomic replacement of the chosen destination. These resources have independent lifetimes.

## Accessibility tree (`ui_core.a11y.pack_wire`)

Each frame a host calls `ui_core.root.sync_a11y`; when `update_count` changed it packs the tree and hands it to the platform. The wire is `root_id`, `focused_id`, a list of `u32` words and a UTF-8 buffer. Nodes are in pre-order, 20 words each (`A11Y_NODE_WORDS`):

| Word | Meaning |
|---|---|
| `0` | Node id (stable for as long as the node lives) |
| `1` | Role number (below) |
| `2` | Flags (below) |
| `3`..`6` | Bounds `x`, `y`, `w`, `h` as `f32` bits, in window points |
| `7`, `8` | Name: offset and length in the UTF-8 buffer |
| `9`, `10` | Value text: offset and length |
| `11` | Number of children; they follow the node, each with its own subtree |
| `12`..`14` | Range value, minimum, maximum as `f32` bits (with the range flag) |
| `15` | Level of a tree row or heading, from 1; `0` when not given |
| `16`, `17` | Position (from 1) and count: a row's row number and the table's row count, a cell's column and the column count, otherwise the item's place in its set. `0` when not given |
| `18`, `19` | Selection anchor and focus of a text input, as byte offsets into its value |

Flags (`A11Y_FLAG_*`): `1` focused, `2` disabled, `4` has a checked state, `8` checked, `16` partly checked, `32` can be selected, `64` selected, `128` can be opened, `256` open, `512` toggle button, `1024` pressed, `2048` opens a popup, `4096` modal, `8192` read only, `16384` multi-line text, `32768` has a range, `65536` vertical, `131072` answers a press.

Roles (`role_to_u32`): `0` window, `1` group, `2` button, `3` label, `4` text input, `5` scroll view, `6` image, `7` dialog, `8` check box, `9` switch, `10` radio button, `11` radio group, `12` slider, `13` spin button, `14` progress bar, `15` combo box, `16` list box, `17` option, `18` menu, `19` menu bar, `20` menu item, `21` checkable menu item, `22` radio menu item, `23` tab list, `24` tab, `25` tab panel, `26` tree, `27` tree row, `28` table, `29` row, `30` cell, `31` column header, `32` list, `33` list item, `34` toolbar, `35` separator, `36` tooltip, `37` alert, `38` status, `39` heading, `40` link.

- **What is left out**: the core lists only what says something. Hidden subtrees (`SemHidden`), boxes with neither a role nor a name (their children take their place), images and icons without a name, empty text, and the text and pictures inside a control that is read as one thing (`role_is_leaf`: its name is that text). A host adds no pruning of its own; the root is always node 0 with role `0`.
- **Focus**: `focused_id` is the node assistive technology should treat as focused, and it is the only node with the focused flag. It is the item marked `SemActive` when there is one (the highlighted option of an open list), else the node holding keyboard focus, or the first listed node inside it when that node is itself left out. `0xffffffff` means none.
- A **press** sends a primary click at the centre of a node's bounds. On macOS, only clickable nodes and text inputs can receive this action. The host checks that the element is enabled, its centre is inside the content and its window has no blocking sheet. Each window owns its own element identities.
- **Hosts**: macOS builds one `NSAccessibilityElement` per node under the view (the root's children attach to the view, since the `NSWindow` is the accessibility window). The web builds one DOM element per node in `web/a11y_dom.js`; the canvas keeps DOM focus and names the focused node with `aria-activedescendant`. Linux stores the wire and nothing reads it (no AT-SPI bridge). The Fuchsia host does not take it.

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
| `10` | On macOS, use the app-drawn title bar with the traffic lights centered in a compact toolbar. WindowState reports the resulting height and insets. Commands `7` and `8` leave compact mode. |

An app marks its title bar with the `WindowDrag` style; `ui_core` then emits `SigWindowDrag`, and each host's `handle_host_signal` sends command `5` or `9`.

## System notifications (`ui_core.notify`)

An app posts with `ui_core.root.notify_post`, takes back with `notify_remove`, and asks with `notify_permission`; these reach the host as `SigNotifyPost`, `SigNotifyRemove` and `SigNotifyPermission`. The host answers through `ui_core.root.handle_notify_click` (`SigNotifyClick`: the notification's id, the button's id or empty for the body, typed text, an activation token, and the info pairs the app attached) and `handle_notify_permission` (`SigNotifyPermissionIs`). `ui_core.root.window_activate(token)` brings the window forward after a click.

Permission codes: `0` allowed, `1` allowed quietly, `2` not decided, `3` denied, `4` no notification service.

- **Linux**: no library. `ui_host_linux/dbus.hirsel` is a D-Bus client written in Hirsel and `notify.hirsel` the state machine over it; the shim only opens the session bus socket (`/run/user/<uid>/bus`, or `/run/flatpak/bus` in a Flatpak sandbox) and adds it to the event wait. Outside a sandbox it calls `org.freedesktop.Notifications`; inside it asks `org.freedesktop.portal.Notification` first. Signals count only when they come from the bus name that owns the service. The window is raised with `xdg_activation_v1` and the token the server sent. There is no question to put to the user: a service that answers means allowed. A reply box is not sent. `ui_host_linux.host.notify_alone` posts from a program with no window.
- **macOS**: `UNUserNotificationCenter`, loaded from the framework bundle at run time; it needs a bundled, signed app outside the temporary folders, and reports "no service" otherwise (`pyra build examples/workbench_darwin` makes one of the workbench). The notification travels as `ui_core.notify.encode` bytes, the click comes back as the bytes `decode_click` reads. Buttons with a reply box are text input actions.
- **Web**: the browser's `Notification` (`ui_host_web/web/notify.js`). Posts, removals and the permission question leave in the `WebFrame` (`notify_posts`, `notify_removes`, `notify_permission`, `window_activate`); clicks and the answer come back as `EvNotifyClick` and `EvNotifyPermission`. A page cannot show buttons or a reply box without a service worker, so actions are not sent, and a click after the page is closed is not delivered.

## System library declarations per target (`FFI-3`)

- **macOS (`aarch64-apple-darwin`, floor 26.0):**
  - `win_native` (`Initial`) uses `["AppKit", "CoreFoundation", "CoreGraphics", "objc"]` with dynamic `objc_allocateClassPair` and `CADisplayLink` via `[nsView displayLinkWithTarget:selector:]`.
  - `gpu_native` (`Any`) uses `["Metal", "objc"]`.
  - `text_native` (`Any`) uses `["AppKit", "CoreFoundation", "CoreGraphics", "objc"]`. `font_tables` resolves a named static TrueType face and copies only the tables needed by `ui_text.ttf` into an in-memory SFNT directory. A short buffer returns the size without writing.
  - `document_native` (`Any`) uses `["objc"]` and the private `hdarw_copy_selected_url` operation of `win_native`.
- **Linux (`x86_64-unknown-linux-gnu`, `aarch64-unknown-linux-gnu`):**
  - `window` (`Initial`): `["wayland-client", "xkbcommon"]` (static `wayland-scanner` tables localized to satisfy `FFI-3` prefix check).
  - `gpu` (`Any`): `["vulkan"]` (`libvulkan.so.1` >= 1.3.239).
- **Fuchsia (`x86_64-unknown-fuchsia`, `aarch64-unknown-fuchsia`, on `fuchsia-ui-ffi` branch):**
  - `window` (`Initial`): `["zircon", "fdio"]` (static FIDL wire v2 over `zx_port_wait`; `input3.Keyboard` replaces `xkbcommon`).
  - `gpu` (`Any`): `["zircon", "fdio", "vulkan"]` (`libvulkan.so` with no `.1` suffix; Sysmem2 + `VK_FUCHSIA_buffer_collection` + `VK_EXT_queue_family_foreign` + `VK_FUCHSIA_external_semaphore`, plus CPU linear VMO + `zx_cache_flush` fallback).
