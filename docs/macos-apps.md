# Build a macOS app with Hirsel

Hirsel owns the UI tree, layout, drawing, animation, focus and interaction. Write buttons, toolbars, tabs, editors, tables, sidebars and inspectors in Hirsel. The Mac host supplies the window, text services, system menus and the Metal renderer. Embed an OS view when it provides a capability such as interactive maps, document rendering, web navigation or video playback. This division is close to the custom rendering approach of [GPUI](https://www.gpui.rs/).

| To see | Start with |
| --- | --- |
| A small map with a Hirsel toolbar and two file viewers | [Hirsel Atlas](../examples/atlas_darwin/main.hirsel) |
| Files, search, undo, menus, panes, Settings and session restoration | [Notes UI](../examples/notes_app/notes.hirsel) and [Notes Mac entry point](../examples/desktop_darwin/main.hirsel) |
| Photos, playback, web content, maps and authentication | [Hirsel Preview](../examples/native_darwin/preview.hirsel) |
| OS access, product configuration and signing | [Device services](macos-device-services.md), [Swift app services](macos-apple-services.md) and [verification](macos-verification.md) |

## Create a project

Use a native Apple Silicon terminal, macOS 26 or newer, the packaged Hirsel 0.5.2-pre compiler with its macOS link recipe, and Xcode or the Command Line Tools. The Swift profiles require a Swift 6 compiler with the macOS 26 SDK or newer. From this checkout run

```sh
./tools/pyra/install.sh
export PATH="$HOME/.local/bin:$PATH"
pyra create my_app --platform macos --identifier dev.example.my-app --features maps
cd my_app
pyra doctor
pyra run
```

The starter displays a Hirsel counter and an interactive MapKit map. Omit `--features maps` for just the counter. You can also run the checked-in apps with `pyra run examples/atlas_darwin`, `pyra run examples/desktop_darwin` or `pyra run examples/native_darwin` from the repository root.

* Edit [`app/app.hirsel`](../tools/pyra/templates/app.hirsel.in). Its `run` function receives typed services and arguments. Put platform-independent state and view code in an authority-free package when sharing UI across hosts.
* `pyra.toml` configures the app, its bundle identifier, plugins, resources, entitlements and signing identity. `pyra describe` prints the resolved configuration. Review `PrivacyInfo.xcprivacy` against [Apple’s list of API reasons](https://developer.apple.com/documentation/bundleresources/app-privacy-configuration/nsprivacyaccessedapitypes/nsprivacyaccessedapitype) and your actual data practices.
* A starter includes the framework under `vendor/`, `hirsel.lock` and `.pyra-generated.json`. Keep them with the project. Reinstalling Pyra updates the tools and future starters. Existing projects keep their own copies.
* The Hirsel executable handles configuration parsing, compiler invocation, bundle staging and signing. The [project companion](../tools/pyra/project) runs with the isolated system Python standard library. The installer pins its archive, tool inputs and offline SDK. Reinstall after changing the compiler, system tools or host features. `PREFIX` changes the installation directory.

## Select capabilities

Change `[macos].plugins` and run `pyra sync`, then `pyra doctor`. For example, to add PDFKit and Quick Look while keeping the map, set

```toml
[macos]
minimum_system_version = "26.0"
plugins = ["maps", "viewer"]
resources = ["PrivacyInfo.xcprivacy"]
```

`sync` owns `app/main.hirsel`, `app/hirsel.hcfg` and `app/plugins.hirsel`. It checks for local edits, regenerates grants and registrations, and rolls those changes back if the new project fails to type-check. Remove references to a service before removing its grant. You own the app code, entitlements, usage descriptions and privacy manifest. Existing hand-written packages can keep explicit grants and register providers directly. See the [plugin guide](macos-plugins.md#choose-the-grants).

For sandboxed apps, `pyra create --sandbox` includes common entitlements for the selected plugins. After a change, `pyra doctor` suggests any missing [network access](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.network.client), [read access to user-selected files](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.files.user-selected.read-only) or [app-scoped bookmarks](https://developer.apple.com/library/archive/documentation/Miscellaneous/Reference/EntitlementKeyReference/Chapters/EnablingAppSandbox.html). Choose what the app uses. A PDF viewer that only reads bundled resources can omit panel access. A map of fixed places needs no location grant.

| Plugin names | What the generated bindings provide |
| --- | --- |
| `documents`, `folders`, `bookmarks`, `preferences`, `storage`, `system`, `resources`, `images` | Typed capabilities on `services`. Pass the individual grant to the operation. |
| `maps`, `viewer`, `webview`, `video` | `plugins.open` registers providers on a window. A declaration in the tree creates the actual view. |
| `auth`, `login` | LocalAuthentication or a browser authentication session. `login` also needs random bytes for the protocol. |
| `store`, `photos`, `keychain`, `google` | Separate channels and grants for [signed app services](macos-apple-services.md). |
| `camera`, `microphone`, `audio`, `screen`, `location`, `bluetooth`, `contacts`, `calendar`, `spotlight`, `icloud`, `hotkeys` | Optional [device and account integrations](macos-device-services.md) in the selected Swift host. |

The only default grants are `DarwinWin`, `DarwinGpu` and `DarwinText`. A plugin selection determines the build profile. A service such as `auth` uses a generated channel constant (`plugins.AUTH`) and app-chosen request IDs. Match replies on the originating window and channel. Use the same channel for the service’s follow-up calls. Google Sign-In has a single callback scheme owner. Keep its channel on one window and use `mac.app.open` for additional windows that do not need that registration.

## Embed a map

This view builder needs only `ui_core` and `ui_widgets`. With `maps` selected, add `office` to `app/app.hirsel`. In the starter’s `if plugins.HAS_MAPS` block replace the existing map construction with `list.push(mut children, office(size.w - 48.0))`. The starter’s `map_key()` identifies the view in the window and in the smoke check. The pin ID `1` identifies an annotation in that map.

```hirsel
fn office[Msg](width: f32) -> ui_core.vnode.View[Msg] {
    let point = ui_core.desktop.Coordinate(latitude: 52.373, longitude: 4.893)
    let area = ui_core.desktop.MapRegion(center: point, latitude_delta: 0.06, longitude_delta: 0.08)
    ui_widgets.media.map(map_key(), [W(width), H(300.0)],
        area, Streets, true, [
            ui_widgets.media.Pin(id: 1, point, title: "Amsterdam", subtitle: "Meeting point"),
        ])
}
```

[MapKit](https://developer.apple.com/documentation/mapkit/mkmapview) can fetch map tiles. It receives the coordinates you supply. Showing a map does not request the device’s location. `Streets`, `Satellite` and `Hybrid` choose map content. Set `interactive` to false for a static viewport. Each map accepts up to 1,024 pins with unique nonzero IDs, valid coordinates and nonempty titles. [The constructor](../ui_widgets/media.hirsel) checks the region, labels and encoded size.

Use `ui_widgets.media.map_with_lines` with the same arguments followed by a list of `Polyline(points, stroke, width)` values. [Atlas](../examples/atlas_darwin/main.hirsel) connects three waypoints with a sample path. The app supplies the coordinates, [MKPolylineRenderer](https://developer.apple.com/documentation/mapkit/mkpolylinerenderer) draws the lines and MapKit handles pan and zoom. This does not calculate driving or walking directions. Use at least two coordinates per path, up to 64 paths and 16,384 points in total. The combined pin and path model must fit in 1 MiB. Widths are positive and limited to 64 points.

Call `mac.app.draw` to mount or update the scene. The map retains its pan position across unrelated redraws. A changed model region updates the viewport. `mac.maps.recenter(window.win, key)` returns to the declared region. `mac.maps.select_pin(window.win, key, id)` selects an existing annotation. `mac.maps.fit_pins(window.win, key)` uses [MapKit’s annotation fitting](https://developer.apple.com/documentation/mapkit/mkmapview/showannotations(_:animated:)) to show every pin. Decode `SigDesktop(SurfaceEvent(key, topic, data))` with [`mac.maps.event(topic, data)`](../ui_host_darwin/maps.hirsel) for `RegionChanged`, `PinSelected` or `MapFailed`.

## Other specialized views

| Hirsel declaration | Host and behavior |
| --- | --- |
| `ui_widgets.media.pdf(key, ops, source)` | [PDFKit](https://developer.apple.com/documentation/pdfkit/pdfview). Use `PdfData(bytes)` up to 1 MiB, `BundlePdf(name)` or `EmptyDocument` followed by an Open selection. Bundle and selected documents are limited to 64 MiB. [Commands](../ui_host_darwin/viewer.hirsel) cover page changes, zoom, fit, clear and current position. Page indices start at zero. Handle link and print requests in the app. |
| `ui_widgets.media.quick_look(key, ops)` | [Quick Look](https://developer.apple.com/documentation/quicklookui/qlpreviewview) for an Open selection. File types and rendering depend on installed system support. Use `Clear` or remove the node to release the preview. |
| `ui_widgets.media.web(key, ops, source)` | WebKit with `Html(text)` or `WebUrl(url)`, private storage, scripts disabled and no script bridge. HTML can still request external resources. Use trusted content and a content security policy. [Lower-level options](macos-plugins.md#web-content) support explicit script policies. |
| `ui_widgets.media.movie(key, ops, source)` | AVKit with `Resource(name)`, `Https(url)` or `OpenSelection`. Use `mac.video.open_in` for a panel selection. Keep the node mounted to retain playback position and pause explicitly while hidden. |

For a file, present an Open panel on the same window. In the `DialogFinished(id, result: FilesChosen(_))` handler, draw the viewer if necessary and call `mac.viewer.open_in(window.win, key, id, 0)` **before the next poll**. The final parameter is the selection index. The host claims the read-only selection. A path from a drag, URL, Save panel or another window cannot substitute for it. [Atlas’s update function](../examples/atlas_darwin/main.hirsel) shows the whole sequence.

### View lifetime and events

Use a stable nonzero key unique across the window. The [host](../ui_host_darwin/surfaces.hirsel) attaches the provider at presentation, updates its frame, rectangular clip and opacity, and releases it when removed or replaced. It skips unchanged content and coalesces updates while a model change is pending. Redraw when the event loop returns a dirty flag. A repeated identical model preserves interactive state. Use an explicit command to reset it.

* `mac.host.surface_mounted(win, key)` tests attachment. `mac.host.focus_surface(win, key)` requests native focus. Interactive maps and document views can join Tab traversal. The player and browser manage their own internal focus.
* `SigDesktop(SurfaceReply(key, method, result))` reports model and command results. Method zero with `PlatformUnsupported` means the view could not mount. Check for invalid keys, a missing grant, missing profile or exhausted plugin capacity. Provide a Hirsel fallback on unsupported hosts.
* A command returning false was refused and has no subsequent reply. Use the typed command and event helpers for the current provider. Avoid passing credentials, arbitrary paths or pointers in surface models.
* OS views are rectangular overlays above Metal. They can be hidden by modal layers. They do not appear in pure Hirsel screenshots or support arbitrary rotations, masks and interleaving with painted content. For composited video, use [plugin frames](macos-plugins.md#movie-playback-and-plugin-frames).

## Windows, commands and app state

[`mac.app`](../ui_host_darwin/app.hirsel) owns one window and one render root per scene. `plugins.open` sets up fonts, the initial theme settings and selected services. Supply `Some(timeout_ms)` to `mac.app.events` once per turn, then `None` for the other windows. `mac.app.pending` settles follow-up signals without advancing the native batch. `mac.app.frames` controls continuous ticks. `mac.app.present` reuses the current tree. [The host reference](macos.md) covers close requests, menu bar utilities, Dock commands, shortcuts, file panels and sheets.

* Build menu models with [`ui_core.actions`](../ui_core/actions.hirsel). Stable names map menu and shortcut invocations back to the same `SigAction(Msg)` as a toolbar click. `mac.app.menus` rejects duplicate IDs and updates the system menu only when needed. Use global hotkeys only for actions that should work outside the foreground app.
* The [Notes layout](../examples/notes_app/notes.hirsel) uses Hirsel’s shell, resizable panes and popover over a custom toolbar with system window buttons. [`collection`](../ui_widgets/collection.hirsel), [`table`](../ui_widgets/table.hirsel) and [`tree`](../ui_widgets/tree.hirsel) keep large collections, tables and outlines in the same rendering and accessibility system.
* Built-in text editors own their edit history. Use `ui_core.root.editor_action` and `find_in_editor` for explicit editing and search. For other model changes [`ui_core.history`](../ui_core/history.hirsel) keeps a bounded set of undo and redo snapshots. Use a nonzero group for a continuous gesture and call `end_group` when it ends.
* [`mac.session`](../ui_host_darwin/session.hirsel) stores recent file names, identifiers and app-scoped read-only bookmarks. Notes asks the user to enable history and restoration in Settings. It restores up to 12 selected files, never unsaved edits. Turning off history clears these entries. Window restoration checks available screens. See [the Mac entry point](../examples/desktop_darwin/main.hirsel) for handling missing files and a single reusable Settings window.

For a grid, use `collection.visible` to build only the tiles needed for `collection.collection_view`. Route a tile's action to `collection.on_click(mut grid, mut root, index)`. This leaves keyboard focus on the collection when the selected tile scrolls out of view. Pass the root's focused key to `collection.on_key` for navigation. Call `collection.sync` after layout and redraw when it returns true.

## Iterate and distribute

```sh
pyra preview                      # Watch source and resources
pyra run --smoke                  # Hidden startup if the app implements --smoke
pyra build --release --no-register
pyra doctor --signed-app "target/bundle/macos/My App.app"
pyra distribute --ad-hoc          # Local test archive
```

`pyra preview` and `pyra run --watch` rebuild on changes and restart only their own child after a successful build and signature check. A failed edit leaves the previous preview running. This is a process restart. In-memory state resets. `preview --once` skips watching. The preview stage is separate from the normal bundle. For an app of your own, implement `--smoke` explicitly before relying on it to suppress windows or prompts.

`pyra build --release` optimizes a local build. `pyra distribute` stages a release, verifies signatures, packages an archive and tests extraction. Apple distribution requires an appropriate signing identity. Notarization requires an explicit submission flag. See [signing and release verification](macos-verification.md#distribution).
