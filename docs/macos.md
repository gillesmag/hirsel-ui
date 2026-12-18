# Building a native macOS app with Hirsel UI

Start with [building a Hirsel app](macos-apps.md) for project setup, typed commands and specialized system views. This guide describes the lower-level window and event APIs. The [Flutter comparison](macos-parity.md) and [plugin reference](macos-plugins.md) cover individual capabilities.

[Hirsel Notes](../examples/desktop_darwin/main.hirsel) pairs each AppKit window with a Metal renderer and a [Hirsel editor, sidebar and inspector](../examples/notes_app/notes.hirsel). Try ⌘N, ⌘O, ⌘S, ⌘F, ⌘I, ⌘, and Window → Keep on Top. Drop text into a note or drag text out from its footer. Open accepts UTF-8 text or Markdown up to 128 KiB. Save As asks for the destination every time. For a stable app identity and optional recent-file restoration use `pyra run examples/desktop_darwin`.

```sh
hirsel build examples/desktop_darwin -o target/desktop_darwin
./target/desktop_darwin --smoke
./target/desktop_darwin
```

The smoke run uses two hidden notes and a hidden Settings window. It tests a menu action, drop, resize, preferences, undo and search focus without saving user state. It needs a macOS GUI session with Metal. The checked-in archives target Apple Silicon. The current Hirsel toolchain sets the executable's minimum macOS version to 26.0.

## Desktop host background

The comparison uses common app tasks from Flutter's [clipboard](https://api.flutter.dev/flutter/services/Clipboard-class.html), [platform menus](https://api.flutter.dev/flutter/widgets/PlatformMenuBar-class.html) and [platform events](https://api.flutter.dev/flutter/dart-ui/PlatformDispatcher-class.html), plus its [file selector](https://pub.dev/packages/file_selector), [URL launcher](https://pub.dev/packages/url_launcher) and the community [window manager](https://pub.dev/packages/window_manager). [React Native macOS](https://github.com/microsoft/react-native-macos) and [Appearance](https://reactnative.dev/docs/appearance) are additional references for desktop integration. This table records the earlier transition to a multi-window desktop host. The [current comparison](macos-parity.md) uses that host at `fff219c` as its starting point.

| Task | Earlier single-window host | Multi-window host at `fff219c` |
|---|---|---|
| Run multiple windows | One active event target and one pending resize drawable | Independent input, menus, sheets, display links and drawables with one shared event pump |
| Control a window | Title, minimum size, zoom, minimize, fullscreen and title bars | Also size, maximum size, positioning, centering, visibility, floating level, opacity, resize policy, document proxy, edited indicator and close confirmation |
| Follow the OS | Scale and focus events | Display bounds, work areas, refresh rates, window state, app activation, hide, reopen, appearance, accent, accessibility preferences and locale |
| Copy and paste | Text through a fixed 64 KiB buffer | Exact-length UTF-8, HTML, RTF, PNG, file URLs, links, type and change queries, optional change events and clearing |
| Use installed fonts | Each example loaded files from a hard-coded directory | Named static TrueType faces, including faces in collections, and a shared set of UI fonts |
| Type through an input method | Short composition payloads and no surrounding text | Per-event text, marked and selected ranges, surrounding-text queries and replacements in built-in inputs and opt-in editors |
| Offer native commands | Fixed application, Edit and Window commands | Per-window menu bars, shortcuts, nested and checked items, contextual menus, a native Share item, Dock menus and status items |
| Support assistive input | One accessibility event target | Per-window accessibility elements and [press actions](https://developer.apple.com/library/archive/documentation/Accessibility/Conceptual/AccessibilityMacOSX/ImplementingAccessibilityforCustomControls.html) limited to enabled clickable controls and text inputs outside blocked windows |
| Choose files and ask questions | No common panel API | Nonblocking Open, Save, folder and alert sheets with cancellation and optional file access scoped to the selection |
| Exchange content with other apps | No host-level drag and drop, deep link or workspace API | Text, link and file drags in both directions, Finder open events, URL scheme delivery, browser or mail launch, Finder reveal, Dock badge and attention |

The host already provides native notifications, accessibility elements, emoji rasterization, IME candidate positioning, pointer capture, trackpad scrolling and pinch, custom title bars and frame tracing. See the [host protocol](../hosts/PROTOCOL.md) for lower-level details.

## Wiring a window

Use the [example package](../examples/desktop_darwin/hirsel.hcfg) for dependency and grant syntax. The snippets use its `mac` alias for `local/ui_host_darwin`. Apps using the dependency name `ui_host_darwin` can spell `mac.host` as `ui_host_darwin.host`.

| Grant under `program.grants` | Purpose |
|---|---|
| `Foreign("local/ui_host_darwin@0/host/DarwinWin")` | AppKit windows and services on the initial thread |
| `Foreign("local/ui_host_darwin@0/host/DarwinGpu")` | Metal rendering and waking the pump |
| `Foreign("local/ui_host_darwin@0/host/DarwinText")` | Optional installed font lookup and color emoji rasterization |
| `Foreign("local/ui_host_darwin@0/document/DarwinDocuments")` | Optional I/O for Open and Save selections |
| `Foreign("local/ui_host_darwin@0/document/DarwinFolders")` | Optional read-only access to user-selected folders |
| `Foreign("local/ui_host_darwin@0/document/DarwinBookmarks")` | Optional access to remembered selections |
| `Foreign("local/ui_host_darwin@0/preferences/DarwinPreferences")` | App-local settings and recent document metadata |

Notes needs no directory grant. The types in [`ui_core.desktop`](../ui_core/desktop.hirsel) are pure values. No additional authority is required for shared view code or its tests.

```hirsel
let mut opts = mac.host.window_options(800, 540)
opts.centered = true
opts.prevent_close = true
let mut win = mac.host.open_window_with_options(win_cap, gpu_cap, "Notebook", opts, list.new())?
mac.host.set_min_size(win, 400, 260)
mac.host.set_frame_ticks(win, false)
mac.host.set_drop_types(win, [DropText, DropUrl, DropFiles])
```

`open_window` keeps the original defaults. `window_options` also accepts `visible`, `resizable`, `always_on_top` and `titlebar`, which can be `SystemTitlebar`, `IntegratedTitlebar` or `CompactTitlebar`. By default, new visible windows cascade from the key window. The `window_id` stays stable for the resource lifetime. Each window needs its own render root. Use `mac.host.scale_factor(win)` as its initial scale.

For a single window, call `pump_app` on each turn. It handles clipboard, input method, cursor and notification requests before the next event can move focus. The return value pairs a redraw flag with the signals your application needs to handle. See the [Demo loop](../examples/demo_darwin/main.hirsel) for a complete example.

```hirsel
let (redraw, take signals) = mac.host.pump_app(mut win, mut rr, timeout_ms)
for take signal in take signals {
    match take signal {
        SigDesktop(CloseRequested(..)) => mac.host.request_close(mut win),
        _ => {},
    }
}
```

For multiple windows, call `pump_app` once on the first live window and `drain_app` once on each other window. Finish processing and presenting all windows before the next pump. This gives a live resize a chance to present inside AppKit's transaction.

Applications that need to run their own logic between events can use the loop below. See `step` and `process` in Notes. If an app's signal handler requests another paste, call `drain_app_signals` again before sleeping. Apps that intercept platform requests can keep using `pump_into_root`, `drain_into_root`, `ui_core.root.drain_signals` and `mac.host.handle_host_signal`.

```hirsel
let n = if first { mac.host.poll(mut win, timeout_ms) } else { mac.host.drain_events(mut win) }
let mut dirty = false
for i in 0 .. n {
    if mac.host.dispatch(mut win, mut rr, i) { dirty = true }
    let signals = mac.host.drain_app_signals(mut win, mut rr)
    // Handle signals here, before the next event can move focus.
}
```

Each `SigDesktop(event)` belongs to the window whose root produced it. By default, a protected window stays open on ⌘W or the close button and emits `CloseRequested(quit: false)`. Quit asks every protected window with `quit: true` and closes unprotected windows. Call `request_close(mut win)` to accept. Leave the window alive to decline. `should_close` tells the app when to drop the window or call `close_window(take win)`. Keep at least one hidden window alive and pumping for a status-only app.

## Window and system state

* `window_info` returns the current frame, content size, display id, scale and flags for focus, visibility, minimization, occlusion, resizability, floating level, edited state, fullscreen and zoom. Requery on `WindowChanged`. Resize and scale events already update the root's viewport.
* `screens` returns the primary screen first. `set_position` uses the upper left of the outer frame relative to the primary screen's upper left. Other displays can have negative coordinates. `set_size`, `set_min_size` and `set_max_size` use **content** points. A zero limit lifts that dimension. AppKit can constrain positions. Invalid sizes and changes incompatible with fullscreen return `false` from `set_size`.
* `show` orders a window forward without taking focus. `activate` also brings the app forward. `hide`, `restore`, `minimize`, `center`, `toggle_maximize` and `set_fullscreen` operate on that window. Use `set_opacity` with a value from 0 to 1.
* `system_settings` includes light or dark appearance, sRGB accent, increased contrast, reduced motion and transparency, differentiation without color, VoiceOver, app activity, visibility and locale. Requery settings and screens on `SettingsChanged`. `AppStateChanged(active, hidden)` and `AppReopened` report application lifecycle events. Apps decide how these preferences affect their views and animations.
* `set_dock_badge` sets the application badge, with an empty string clearing it. Keep the token from `request_attention` to call `cancel_attention` later.
* Use `ui_core.root.notify_post` for system notifications in a signed bundle. Set [`native_services = true`](macos-plugins.md#build-and-run) in the app’s `[macos]` table to link UserNotifications explicitly. [Hirsel Chat](../examples/chat_darwin/pyra.toml) and [Hirsel Studio](../examples/workbench_darwin/pyra.toml) use this option. Clicks return to the window that posted them. If that window has closed or the app relaunched, the front window receives the click. Permission checks return only to the requesting window.

## Installed fonts and emoji

`mac.host.register_font(text_cap, mut rr.fonts, "Menlo-Regular")` returns `Some(font_id)` for an installed static TrueType face, including a face in a collection. Prefer a PostScript name. The host resolves the face with AppKit and reads the [Core Graphics tables](https://developer.apple.com/documentation/coregraphics/cgfont/table(for:)) needed by Hirsel's renderer. Missing names, private system aliases, variable outlines and CFF faces return `None`. Apps can still register bundled TrueType data with `ui_text.text.register_ttf`.

Use `mac.host.register_first_font(text_cap, mut rr.fonts, ["ArialMT", "HelveticaNeue"])` to choose the first compatible face, falling back to the built-in font 0. For a full set, `mac.host.register_ui_fonts(text_cap, mut rr.fonts)` returns `regular`, `bold`, `italic` and `mono` ids. It tries Arial and Helvetica Neue for proportional text, and Courier New and Menlo for monospace. Call `ui_text.text.enable_emoji(mut rr.fonts)` before layout and use `mac.host.present_root_with_emoji` for color emoji. Register fonts once per render root.

## Clipboard and editing

`clipboard_formats` and `clipboard_has_text` check advertised types. They do not read the user's content. `clipboard_change_count` reads [AppKit's change counter](https://developer.apple.com/documentation/appkit/nspasteboard/changecount). `watch_clipboard(win, true)` opts a window into `ClipboardChanged(count)`. The pump samples the shared counter at most four times a second and can combine multiple changes. Treat the count as a token. Disable watching with `false`.

| Format | Write | Read |
|---|---|---|
| Plain text | `clipboard_set_text(win, text)` | `clipboard_get_text(win)` |
| HTML | `clipboard_set_html(win, html, plain)` | `clipboard_get_html(win)` |
| RTF bytes | `clipboard_set_rtf(win, rtf, plain)` | `clipboard_get_rtf(win)` |
| PNG bytes | `clipboard_set_png(win, png)` | `clipboard_get_png(win)`, also converts a TIFF offered by another app |
| Absolute file paths | `clipboard_set_files(win, paths)` | `clipboard_get_files(win)` |
| Absolute URL plus text fallback | `clipboard_set_url(win, url)` | `clipboard_get_url(win)` |

The setters report success. The getters return `Option`, distinguishing absent data from an empty string. Reads snapshot one representation before allocating the exact size. The limit is 64 MiB per representation. `clipboard_clear` removes the contents. The original `clipboard_set` and `clipboard_get(mut win)` text helpers still work.

Built-in inputs handle ⌘X/C/V/A, undo and redo. The input method sees committed text and selection in focused fields up to 1 MiB. The Services menu can send selected plain text and insert a service's response in these fields. Larger fields still accept composition and commits. An unfinished composition never emits `SigTextChanged`. Custom editors using `set_text_entry` receive committed characters as `SigKey` by default.

For surrounding text in a custom editor, call `ui_core.root.set_custom_ime(mut root, owner, edit)` after each layout. Give each document a distinct owner and publish only its focused field. Ordinary single-character commits still reach key bindings. Handle `SigImeInput` for preedit, explicit replacements and multi-character commits. Check the owner and revision before applying the UTF-8 byte range, show marks without editing the saved value, and commit a replacement in one undo step. Call `clear_custom_ime` when switching to a field that accepts keys alone. Blur and `set_text_entry(false)` discard the context.

## Drag and drop

Drops are disabled until `set_drop_types` is called. `DragOver` gives a position and prospective type. `DragLeave` ends a hover. `Drop` contains `DroppedFiles`, `DroppedUrl` or `DroppedText` and the final content coordinates. The host chooses files first, then a link, then text among the enabled types. It accepts copy operations only. Use `set_drop_types(win, [])` to unregister.

To start an [AppKit dragging session](https://developer.apple.com/documentation/appkit/nsview/begindraggingsession(with:event:source:)), mark the source `Draggable`. On `SigPointerDrag` call `begin_drag_text(win, text)`, `begin_drag_url(win, url)` or `begin_drag_files(win, paths)`. A drag needs a held primary button and at least four points of movement. The file limit is 256 absolute paths. On success AppKit takes over, cancelling the local pointer drag. `DragFinished(copied)` reports whether the destination accepted a copy. Nothing is removed from the source or written to the general clipboard.

## Menus and sheets

For typed actions, use [`mac.app.menus`](../ui_host_darwin/app.hirsel). A menu and a Hirsel button can deliver the same `SigAction`. The host also accepts low-level numeric commands.

```hirsel
let file = ui_core.desktop.Menu(title: "File", items: [
    ui_core.desktop.shortcut(42, "Open…", "o", ui_core.root.MOD_META),
])
let installed = mac.host.set_menu(win, [take file])
```

The key window supplies the menu bar. The names `App`, `File`, `Edit` and `Window` extend the built-in groups, which include About, Services and Emoji & Symbols. Other titles create new groups. Send an empty list to restore the standard menu. Use `item` for a command without a shortcut, `menu_command` to set `checked` and `enabled`, `Separator`, or `Submenu`. Shortcut keys are a single printable ASCII character with Command, Control or Option and optional Shift. Use lowercase letters and set Shift explicitly. Commands such as ⌘S and ⇧⌘S are distinct even when the shifted item is disabled. System and editing shortcuts retain their standard behavior.

For tabbed windows, put `ui_core.desktop.shortcut(43, "Close Tab", "w", ui_core.root.MOD_META)` directly in the File menu. In this window ⌘W sends `MenuAction(43)` and ⇧⌘W closes the window or asks for confirmation. A disabled Close Tab absorbs ⌘W. Removing this command restores the standard shortcut. The red close button always addresses the window.

`popup_menu(win, items, x, y)` schedules a contextual menu in content points. `set_dock_menu(win, items)` supplies commands for the [Dock menu](https://developer.apple.com/documentation/appkit/nsapplicationdelegate/applicationdockmenu(_:)). `set_status_menu(win, title, items)` creates or updates a [status item](https://developer.apple.com/documentation/appkit/nsstatusbar) owned by that window. Empty lists remove either auxiliary menu. The owner receives `MenuAction(id)`. `ShareText(text)` inserts [the system Share item](https://developer.apple.com/documentation/appkit/nssharingservicepicker) for a snapshot of the supplied text. AppKit handles the service the user chooses.

Secondary clicks and Control-clicks both emit `SigRightClick` on keyed views. Use its coordinates with `popup_menu`. For a menu bar utility, set `LSUIElement = true` under `[macos.info]` in `pyra.toml` and open the owner window with `visible = false`.

To attach a custom Hirsel dialog to a window, create a hidden child and call `mac.host.begin_sheet(parent.win, child.win, request_id)`. Continue pumping the child with `mac.app.events`. End it with `mac.host.end_sheet(parent.win, child.win, button)`. The parent receives `DialogFinished`. A window can present one sheet at a time. See [AppKit sheet presentation](https://developer.apple.com/documentation/appkit/nswindow/beginsheet(_:completionhandler:)) and the [host tests](../ui_host_darwin/native/desktop_test.m).

### File panels and alerts

```hirsel
let mut panel = ui_core.desktop.file_dialog(OpenFile)
panel.multiple = true
panel.extensions = ["txt", "md"]
let started = mac.host.show_file_dialog(win, 42, panel)
```

A nonempty `panel.title` also appears in the sheet’s message area. Use `show_file_dialog_for` to add uniform type identifiers or MIME types, or `pick_media` for a photo and movie chooser. Use `OpenFolder` without extension filters, or `SaveFile` with a single `suggested_name`. `directory` must be an absolute path when supplied. File extensions omit the leading dot. `show_alert(win, id, alert)` uses `ui_core.desktop.alert(title, message)` with optional style, buttons and zero-based cancel button index.

One sheet can be open per window. Reuse an id only after receiving its result. If the function returns `false` the request failed to start and there will be no completion. Otherwise keep pumping. `DialogFinished(id, result)` carries `FilesChosen(paths)`, `ButtonChosen(index)`, `PrintFinished(completed)`, `DialogCancelled` or `DialogFailed`. The [print APIs](macos-plugins.md#files-media-and-settings) use the same sheet slot. `cancel_dialog` requests cancellation. Closing the window discards pending callbacks.

### Reading and writing a selected document

The result contains paths. If the app has the optional `DarwinDocuments` grant, it can also claim a document **before polling or draining that same window again**. Use the request id and the zero-based path index.

```hirsel
fn read_first(
    docs: Foreign[mac.document.DarwinDocuments], win: mac.host.DarwinWindow, id: u32,
) -> Result[Bytes, mac.document.DocumentError] waits {
    let doc = mac.document.selected(docs, win, id, 0)?
    mac.document.read(doc, 1048576)
}
```

An Open handle reads a regular file with a caller-provided byte limit. `SelectionUnavailable` includes expired results, invalid indexes and files that cannot be opened. A Save handle supports `mac.document.write(doc, data)` with atomic replacement at the chosen destination. Check `mac.document.writable(doc)` for the mode. A claimed handle can outlive its window. Dropping it closes the descriptor and balances security-scoped access. Pasted paths, drops and Launch Services events grant no I/O.

For `OpenFolder`, use `mac.document.selected_folder(folders, win, id, index)` with `DarwinFolders` in the same batch. `folder_entries(folder, "")` lists the chosen directory. `read_in_folder(folder, "notes/draft.txt", 65536)` reads at most 64 KiB in this example. An app bundle with `DarwinBookmarks` can [remember and reopen](macos-plugins.md#files-media-and-settings) an Open or folder selection using a read-only security-scoped bookmark. The `DarwinStorage` grant covers a separate namespace for app data.

## Links, files and packaging

`can_open_url` and `open_url` allow HTTP, HTTPS and mail links. Web URLs require a host and cannot include credentials. `reveal_file` asks Finder to select an absolute path. `set_represented_file` sets a document's proxy in the title bar and accepts an empty string to remove it. Only launch links after an intentional user action.

For a bundled app, opt in to incoming deep links or document associations in `pyra.toml`.

```toml
[macos]
url_schemes = ["hirsel-demo"]
document_types = ["public.plain-text"]
```

To launch a specific external app scheme, add the following separate list to the bundle.

```toml
[macos.info]
HirselExternalURLSchemes = ["tel", "example-notes"]
```

`can_open_app_url(win, url)` checks for a handler. `open_app_url(win, url)` hands the URL to Launch Services. Both require a literal lower-case scheme in the list. This does not enable file, scripting or data URLs. Construct and validate the entire URL for the intended app and act only on a user gesture. A scheme can have multiple handlers, so keep secrets out of the URL.

Pyra writes `CFBundleURLTypes` and `CFBundleDocumentTypes` with an alternate viewer role for the document types. Use bare schemes and existing uniform type identifiers. `OpenUrl` and `OpenFiles` go to the front window, with launch-time messages queued for the first window. Treat all incoming values as untrusted. Receiving a link never launches it.

## Verification and boundaries

See [macOS verification](macos-verification.md) for the combined run, image comparisons and opt-in signed tests.

```sh
hirsel test --workspace . -j 1
./ui_host_darwin/native/test-desktop.sh
./ui_host_darwin/native/test-text.sh
./ui_host_darwin/native/test-services.sh
./ui_login_darwin/native/test-login.sh
./ui_apple_darwin/tests/test-services.sh
./tools/pyra/test-bindings.sh
./tools/pyra/test-macos.sh
```

The desktop harness links the shipped archives. It uses hidden AppKit windows, a private pasteboard, real Metal layers and temporary documents. It intercepts panel presentation, drag startup, Notification Center, workspace actions and the system status bar. It checks the Share menu item without invoking a service. The test runs both as a plain executable and as a temporary menu bar app. The separate `test-pointer.sh` and `test-trace.sh` checks need an unlocked, unobscured desktop. Pass `--build-only` to either one to check linking without showing windows.

Run `./ui_host_darwin/native/test-desktop.sh --sanitize` to compile the native sources with AddressSanitizer and UndefinedBehaviorSanitizer. The host switches stacks for the AppKit event loop. AddressSanitizer may warn that it cannot handle a no-return call on the alternate stack. The function-type check is disabled for Objective-C message dispatch. Use `MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert ./ui_host_darwin/native/test-desktop.sh` to check the shipped Metal renderer. Rebuild and repin archives with `./ui_host_darwin/native/build.sh` after changing native sources. Run `python3 ui_host_darwin/native/pin-archives.py` to verify all three Darwin packages against their manifests.

The new host calls are macOS-specific. Existing portable views and other hosts keep their event loops. Applications with exhaustive `RenderRootSignal` matches need a branch for `SigDesktop`. Applications that match every desktop event, dialog outcome or cursor variant should cover the additions in [the host protocol](../hosts/PROTOCOL.md). Restoring an entire workspace after quitting remains an app decision.
