# macOS services and native views

[Hirsel Preview](../examples/native_darwin) draws its controls in Hirsel and uses system views for WebKit, AVKit and MapKit. [Hirsel Atlas](../examples/atlas_darwin) adds PDFKit and Quick Look. Start with the [app guide](macos-apps.md) for automatic setup, the [comparison with Flutter](macos-parity.md) for the corresponding libraries and the [desktop guide](macos.md) for the low-level event loop.

## Build and run

The checked-in archives target Apple Silicon, macOS 26 or later and Hirsel 0.5.2-pre. For the full example, use the packaged Hirsel toolchain. From this checkout run

```sh
mkdir -p target
./tools/pyra/macos-host build examples/native_darwin -o target/native_darwin
./target/native_darwin --smoke
./target/native_darwin
```

A bundle adds a stable identity for app files, resources, bookmarks and preferences. Install or rebuild [Pyra](../tools/pyra/install.sh) after a compiler change. To build without registering the sample with Launch Services, run

```sh
./tools/pyra/install.sh
pyra build examples/native_darwin --no-register
"target/bundle/macos/Hirsel Preview.app/Contents/MacOS/native_darwin" --smoke
open "target/bundle/macos/Hirsel Preview.app"
```

In Hirsel Preview, use ⌘O to open a photo, ⇧⌘O to open a movie, ⌘P to print a photo and ⌘1 through ⌘4 to switch tabs. The File and View menus reflect the available services and current selection.

Generated projects select the profile through `[macos].plugins`. Hand-written apps can set `native_services = true` in [pyra.toml](../examples/native_darwin/pyra.toml). The [link profile](../tools/pyra/macos-host) links AVFoundation, AVKit, AuthenticationServices, CoreImage, LocalAuthentication, MapKit, PDFKit, QuickLookUI, UniformTypeIdentifiers, UserNotifications and WebKit into the application. Plain `hirsel build` still works for the basic desktop host. Features depending on optional frameworks need the corresponding classes in the process. Check `mac.host.native_services(win)` and each operation’s result. The probe checks classes independently of hardware, permissions and user settings.

The profile copies the packaged compiler and relative link inputs into an isolated location, using copy-on-write where supported. It adds fixed Apple install names as required link operands with empty export lists. It keeps the installed compiler, runtime, native symbol allowlists, archive checks and grants intact. The direct driver removes its temporary profile after building. Pyra installs a private version alongside its pinned launcher. The driver checks the 0.5.2-pre macOS link recipe (schema 5) and refuses an unknown layout. A future toolchain with first-class framework dependencies could replace this step.

Pyra assembles and signs the app in a staging directory. A missing resource, unreadable provisioning profile or signing failure during staging leaves the previous bundle in place. Use `--no-register` for tests to skip Launch Services registration.

## Choose the grants

Use `mac` as a dependency alias for `local/ui_host_darwin` with `authority: [Foreign]`. The [example package](../examples/native_darwin/hirsel.hcfg) and [entry point](../examples/native_darwin/main.hirsel) show the syntax. For each required row below, add `Foreign("local/ui_host_darwin@0/MODULE/TYPE")` to the program grants and a corresponding `Foreign[mac.MODULE.TYPE]` parameter to `main`. Keep the grants specific to your app.

| Module and type | What it provides |
| --- | --- |
| [`host/DarwinWin`](../ui_host_darwin/host.hirsel) | Initial-thread AppKit windows, events, panels, clipboard, menus, native child placement, feedback, printing, plugin calls and SF Symbols |
| `host/DarwinGpu` and `host/DarwinText` | Metal renderer and optional native font tables and emoji |
| [`system/DarwinSystem`](../ui_host_darwin/system.hirsel) | App metadata, OS version, locale, time zone, languages, hour cycle, metric setting and standard directory paths |
| `system/DarwinResources` | Bounded reads of app bundle resources |
| [`storage/DarwinStorage`](../ui_host_darwin/storage.hirsel) | Files in dedicated app support and cache directories |
| [`preferences/DarwinPreferences`](../ui_host_darwin/preferences.hirsel) | Small nonsensitive settings in NSUserDefaults |
| [`document/DarwinDocuments`](../ui_host_darwin/document.hirsel) | Claim Open or Save selections as scoped document handles |
| `document/DarwinFolders` | Claim an OpenFolder selection, list subfolders and read files beneath it |
| `document/DarwinBookmarks` | Remember, list and forget bookmarks. Reopen files with `DarwinDocuments` and folders with `DarwinFolders`. |
| [`images/DarwinImages`](../ui_host_darwin/images.hirsel) | Decode images into `ImageStore` and export PNG |
| [`maps/DarwinMaps`](../ui_host_darwin/maps.hirsel) | Interactive MapKit map with app-specified coordinates and pins |
| [`viewer/DarwinViewer`](../ui_host_darwin/viewer.hirsel) | Embedded PDFKit and Quick Look views |
| [`controls/DarwinControls`](../ui_host_darwin/controls.hirsel) | Optional low-level AppKit adapter, including secure form fields |
| [`webview/DarwinWebView`](../ui_host_darwin/webview.hirsel) | WKWebView with a choice of script, storage and messaging policies |
| [`video/DarwinVideo`](../ui_host_darwin/video.hirsel) | AVPlayer with a native view or composited frames |
| [`auth/DarwinAuthentication`](../ui_host_darwin/auth.hirsel) | LocalAuthentication policy queries and prompts |

The optional [web login package](../ui_login_darwin) has its own grant and `Random` requirement. For the system Photos picker, direct PhotoKit access, Google Sign-In, StoreKit 2 or Keychain, see [Swift application services](macos-apple-services.md). Each service has a separate grant. The Foundation data APIs work without opening a window. The host can run several windows, each with a separate set of channels. These grants describe operations available to a program. All statically linked native code is part of the app's trusted code.

## Declare specialized views

Use [`ui_widgets.media`](../ui_widgets/media.hirsel) for maps, PDF, Quick Look, web and movie content. In a hand-written package register the providers you need once per window with `mac.maps.enable`, `mac.viewer.enable`, `mac.webview.enable` and `mac.video.enable`. Each takes its own grant and `mut win`. A starter’s `plugins.open` handles this step. [The app guide](macos-apps.md#view-lifetime-and-events) covers model updates, focus and disposal. See [Atlas](../examples/atlas_darwin/main.hirsel) for a complete example.

## Bind a native view manually

Use the following lower-level API for an existing plugin that provides an NSView directly. The optional [control adapter](../ui_host_darwin/native/control_test.hirsel) demonstrates manual binding. Applications normally compose their controls in [`ui_widgets`](../ui_widgets).

1. Give an ordinary layout box a stable, nonzero key and enough space for its control. Use an empty, pointer-enabled box without duplicate accessibility semantics.
2. Install the control once on an unused nonzero channel. Bind that channel to the box. Rebuild the surrounding Hirsel view as usual. The host synchronizes frames during root submission.
3. Handle `SigDesktop(PlatformEvent(channel, topic, data))` on the owning root. For a control, call `mac.controls.event(topic, data)`. For a request, match `SigDesktop(PlatformReply(channel, id, result))` with the same channel and request id.

```hirsel
fn attach_search(
    cap: Foreign[mac.controls.DarwinControls], mut win: mac.host.DarwinWindow, key: u64,
) -> bool waits {
    if !mac.controls.install(cap, win, 7, SearchField(placeholder: "Filter", text: "")) {
        return false
    }
    if mac.host.bind_native_view(mut win, 7, key) { return true }
    let _ = mac.host.remove_plugin(mut win, 7)
    false
}
```

```hirsel
// After binding, send an asynchronous command and check that it was accepted.
let accepted = mac.controls.command(win, 7, 101, SetAccessibilityLabel("Filter documents"))
```

AppKit handles mouse, keyboard, editing and accessibility for a visible native view. Use `focus_native_view(win, 7)` to request focus and channel zero to return it to the Hirsel view. `focused_native_view(win)` includes AppKit’s field editor.

To put a single control in the same Tab and Shift-Tab order as rendered controls, bind to the key on a focusable wrapper. Use a nonnegative tab index. Plain boxes keep traversal inside the native component, which suits a web page or movie player with its own controls.

```hirsel
ui_core.vnode.focusable(key, 0, 0, ui_core.vnode.box_v([W(240.0), H(30.0)], []))
```

The host clips the view to the visible rectangular region and applies ancestor opacity. Removing a box hides the child. A blocking modal or overlapping higher layer can hide it as well. Call `remove_plugin(mut win, 7)` to dispose it. Hiding a player alone does not pause it.

These are real NSViews above the Metal surface. Avoid designs that require arbitrary interleaving, rotation or nonrectangular masks. Pure Hirsel raster captures exclude native overlays. For video inside a transformed or painted scene, use the frame path below.

The control set includes `Button`, `CheckBox`, `ToggleSwitch`, `SearchField`, `TextField`, `Slider`, `PopUp`, `Segments`, `DatePicker` and `FormField`. Read values with `ReadValue` and `controls.value(result)`. A form field sets an AppKit text content hint. Password, new-password and one-time-code hints use [NSSecureTextField](https://developer.apple.com/documentation/appkit/nssecuretextfield). Form submissions emit `Submitted` without the typed text. An explicit read returns ordinary string and byte data. Keep it out of diagnostics, persisted state and preferences.

## Commands, replies and events

A true result from a command means the host accepted the call. A false result means no completion will arrive. Match the window, channel and request id before decoding a reply. A synchronous native completion also goes through the event queue. A successful load can still be followed by a navigation or playback failure.

| Signal | Handling |
| --- | --- |
| `PlatformReply(channel, id, result)` | One completion for an accepted request while the window lives. Handle `PlatformSuccess(bytes)`, `PlatformError(code, details)`, `PlatformUnsupported`, `PlatformCancelled` and `PlatformOverflow`. |
| `PlatformEvent(channel, topic, data)` | Best-effort notification. Recover current state with a query if needed. |
| `PlatformFrame(channel, width, height)` | A newer video or plugin image is available. Consume the latest frame before rendering. |

The window can hold 32 plugins and 32 outstanding calls, including replies awaiting delivery. Installation options, arguments, replies and individual events have a 1 MiB limit. Oversized or unqueueable reply data yields `PlatformOverflow`. Event payloads share the existing window budget. Use a fresh request id until the old reply is drained. To avoid stale events after removal, drain the previous channel before reinstalling it.

`cancel_plugin_call(win, channel, id)` invalidates a live ticket and queues cancellation. If a completion is already queued, cancellation returns false. Uninstalling cancels outstanding calls. Window teardown disposes its plugins and discards undelivered data. The [protocol](../hosts/PROTOCOL.md) describes the wire format.

## Files, media and settings

| Task | App code and lifetime |
| --- | --- |
| Read app metadata and paths | `system.app_info(sys)`, `system.regional_settings(sys)` and `system.directory(sys, ApplicationSupport)`. Query regional settings again on `SettingsChanged`. Lookup creates no directories and grants no path access. |
| Read a packaged file | Add it to `[macos].resources` and use `system.read_resource(assets, "guide.html", 65536)`. Names are relative to `Contents/Resources`. Regular files only, no parent paths or links, at most 64 MiB. |
| Choose a Retina asset | `system.resolve_resource(assets, "icons/open.png", host.scale_factor(win))` returns the selected relative name and scale. Read `variant.name` with `read_resource`. Supports `icons/open@2x.png` and `icons/2.0x/open.png`. A named file wins over a folder at the same density. Below 2×, prefer the next higher resolution if available. Otherwise choose the nearest with ties going to the lower resolution. Recheck on a scale change. |
| Store app data | `storage.write(files, Support, "draft", data)` creates `Application Support/<bundle-id>/Hirsel` as needed. Use `Cache` for disposable files. `storage.read(files, Support, "draft", limit)` returns `Ok(None)` for a missing file. `storage.names` and `storage.remove` use the same area. Each file has a 64 MiB ceiling. Single names are 1–255 UTF-8 bytes with no leading dot, slash, colon or NUL. The bundle must have an identifier. Linked files are excluded. Writes use a new file and rename. |
| Remember small settings | `preferences.set(prefs, "recent", PrefStrings(names))`, `get`, `keys`, `remove` and `clear` work within the `hirsel.ui.` namespace in the app’s standard [UserDefaults](https://developer.apple.com/documentation/foundation/userdefaults) domain. The serialized limit is 1 MiB. Writes persist asynchronously. Store secrets separately. |
| Choose files | `host.show_file_dialog_for` takes `UniformType("public.image")` or `MimeType("image/jpeg")` filters. `host.pick_media(win, id, ImagesAndMovies, true)` allows multiple selections. Claim a result with `document.selected` in the same delivered batch. Open handles read regular files. Save handles atomically replace the selected target. |
| Browse a folder | Use `OpenFolder`, then `document.selected_folder(folders, win, id, index)` in the same batch. `document.folder_entries(folder, "")` lists the root. Pass a relative subdirectory to list its children. `document.read_in_folder(folder, "photos/summer.jpg", limit)` reads one file, up to 64 MiB. |
| Return to a document | With the user's agreement, call `document.remember(bookmarks, "last", doc)` on an Open handle. `document.reopen(bookmarks, docs, "last")` returns a scoped read-only handle in a later launch. Handle failure by offering Open again. `remembered` lists keys. `forget` removes the record. Existing handles remain valid until dropped. |
| Decode and export | `images.register(images_cap, mut root.images, bytes, 2048)` fits the original inside a 2048-pixel square and applies orientation metadata. The decoder accepts up to 64 MiB and 100 megapixels. The requested edge is 1–4096. `images.png` encodes an image for a Save handle or clipboard. `host.register_symbol` rasterizes an available SF Symbol at 1–512 pixels with a tint. |
| Print | `host.print_text`, `print_pdf` and `print_image` always show Apple's [print panel](https://developer.apple.com/documentation/appkit/nsprintoperation/runmodal(for:delegate:didrun:contextinfo:)). They share a window's single sheet slot with alerts and file panels. Handle `DialogFinished(id, PrintFinished(completed))`. False covers cancellation or failure. Text is limited to 1 MiB and unlocked printable PDF data to 64 MiB. |

A `Folder` keeps the directory descriptor open even after the panel’s window closes. A listing is in filesystem order and contains up to 65,536 `FolderEntry` values within 1 MiB of encoded data. Each has a `name` and a `kind` of `Subfolder` or `RegularFile(size)`. Follow subdirectories explicitly. Names are relative, at most 1,023 UTF-8 bytes including separators. No empty, `.` or `..` path components. The host excludes symbolic links, multiply linked files, other volumes and special files. Each read checks the actual file again. A new listing may differ if another process edits the folder.

Use `document.remember_folder(bookmarks, "library", folder)` with permission to keep access. `document.reopen_folder(bookmarks, folders, "library")` restores the selection without showing a panel. Files and folders share names for `remembered` and `forget`. Each requires its own grant on reopening. Security-scoped bookmarks use the app’s defaults domain under `hirsel.bookmark.v1.`. Their names are independent of ordinary preferences. A user-selected URL, captured in time, starts the scoped access. A file path from a drag, paste or deep link cannot be converted into a document by these APIs. See Apple’s [sandbox file access guide](https://developer.apple.com/documentation/security/accessing-files-from-the-macos-app-sandbox).

### Web content

For a private, scripts-disabled browser, start with `ui_widgets.media.web` and `mac.webview.command_in`. For more control, use the direct channel API below.

Call `webview.install(cap, win, channel, ScriptsDisabled)`, bind a layout key, then `load_html` or `load_url`. [WKWebView](https://developer.apple.com/documentation/webkit/wkwebview) uses a [nonpersistent data store](https://developer.apple.com/documentation/webkit/wkwebsitedatastore/nonpersistent()). Navigation allows HTTP and HTTPS with a host and without credentials, plus `about:blank` for inline content. App Transport Security and the sandbox still apply. Disabling JavaScript leaves network requests possible. Treat untrusted HTML accordingly.

Use `webview.navigation(topic, take data)` for started, finished, failed, blocked and terminated events. `QueryPage` returns URL, title, loading state and back/forward availability through `webview.page(result)`. `ScriptsEnabled` opts into page scripts and `evaluate`. A successful evaluation returns JSON bytes. There is no implicit script access to Hirsel grants.

Choose `webview.install_with_options` to change the defaults. With `storage: Ephemeral` each installation has a fresh data store. A bundled app can use `Persistent` to share WebKit’s default website data store across views and launches. This can retain cookies and login state.

| Message policy | Allowed navigation and delivery |
| --- | --- |
| `NoMessages` | Default. No script message handler. |
| `LocalMessages` | Only inline HTML with an `about:blank` URL. Use only app-controlled HTML and scripts. |
| `SecureMessages(hostname: "app.example.org")` | HTTPS with the exact ASCII hostname and default port. WebKit’s [frame origin](https://developer.apple.com/documentation/webkit/wkframeinfo/securityorigin) must match. No subdomains or inline HTML. |

Both message policies require `ScriptsEnabled`. Call `window.webkit.messageHandlers.hirsel.postMessage("ready")` in the page. A [WebKit script message](https://developer.apple.com/documentation/webkit/wkscriptmessagehandler) from the main frame becomes `Some(ScriptMessage(text))` in `webview.navigation`. The limit is 64 KiB of UTF-8. Objects, numbers and subframe messages are ignored. Navigation checks apply to requests and [responses](https://developer.apple.com/documentation/webkit/wknavigationresponse), including redirect destinations. They don't filter subresources or authenticate individual scripts. Protect the page with an appropriate content security policy, validate messages as untrusted input and keep privileged actions behind user confirmation. See the [local test page](../examples/native_darwin/smoke.hirsel) for a round trip.

Use `webview.set_session_cookie(win, channel, id, hostname, name, value)` to set a [WebKit cookie](https://developer.apple.com/documentation/webkit/wkhttpcookiestore) for one HTTPS host. The session cookie uses path `/`, Secure, HttpOnly and SameSite Strict. The name accepts 1–128 ASCII letters, digits, dots, hyphens or underscores. Use a URL-safe base64 token. The three fields total at most 3,988 bytes. Local messaging disallows cookies through this API. With secure messaging the hostname must match. There is no cookie reader.

Use `webview.clear_data(win, channel, id, kind)` with `CachedFiles`, `Cookies`, `WebStorage` or `AllWebsiteData`. Clearing affects **every site in the selected store**. Persistent views share that store. Wait for the reply before navigating. Cancelling a pending call cannot undo a deletion.

### Movie playback and plugin frames

Use `ui_widgets.media.movie`, `mac.video.open_in` and `mac.video.set_playing` for a keyed native player. Keep playback and visibility policies explicit. The APIs below also support embedded frames.

Install `video` with `InlineControls`, `FloatingControls`, `MinimalControls` or `NoControls` and bind its [AVPlayerView](https://developer.apple.com/documentation/avkit/avplayerview). A new source starts paused. Use `video.load_https` for a credential-free HTTPS URL, `video.load_resource(win, channel, id, "clips/intro.mov")` for packaged media or `video.load_selected(win, channel, id, dialog_id, index)` during delivery of the Open result. The player retains scoped access until unload, replacement or disposal. Local media must be self-contained. [AVFoundation reference restrictions](https://developer.apple.com/documentation/avfoundation/avurlassetreferencerestrictionskey) also prevent a remote playlist from referring to local files. Handle `video.event` and query `QueryPlayback` for transport, position and duration. Seeks use milliseconds, volume spans 0–1 and rate spans 0.25–4. A seek reply acknowledges submission.

For a composited image, install `FrameOutput` without binding a view. Send `RequestFrame` on display ticks while playing, waiting for the previous reply each time. A one-byte success payload reports 1 for publication and 0 when there is no new frame. The host coalesces `PlatformFrame(channel, width, height)` events and retains the latest [pixel buffer](https://developer.apple.com/documentation/corevideo/cvpixelbuffer) from each producer. BGRA and full/video-range NV12 are accepted up to 4096 pixels per axis. Choose one of two ways to draw the frame.

- **Direct Metal sampling.** Register an ordinary poster image once. On a frame event, call `host.take_plugin_texture(win, root.images, channel, width, height, poster_id)`. If true, redraw that same image. Its layout, tint, UV, opacity and clipping apply to the live texture. Metal samples the buffer through [CVMetalTextureCache](https://developer.apple.com/documentation/corevideo/cvmetaltexturecache) without copying its pixels to the atlas. Up to eight channels in a window can each replace a distinct poster. The window keeps the binding until a newer frame, a successful CPU read, source clear, plugin disposal or `host.release_plugin_texture(win, channel)`. Release bindings before switching image stores. The original poster remains in the store, including for PNG export and independent offscreen renders.
- **Copy or fallback.** On a false result, the pending frame remains available. Call `host.take_plugin_frame(mut win, mut root.images, channel, width, height, image_id)` to copy into premultiplied RGBA. Pass zero to allocate, then reuse the returned id for equal dimensions. If the dimensions change, allocate a new id. A stale event may return `None`. Redraw with the resulting image. For other in-place updates that leave atlas size unchanged, call `host.invalidate_images(mut win)` on each affected window.

Native producers should use [Metal-compatible buffers](https://developer.apple.com/documentation/corevideo/kcvpixelbuffermetalcompatibilitykey) backed by [IOSurface](https://developer.apple.com/documentation/corevideo/kcvpixelbufferiosurfacepropertieskey). The AVFoundation plugin requests both. The shader handles SDR NV12 with BT.601 or BT.709 [color matrices](https://developer.apple.com/documentation/corevideo/kcvimagebufferycbcrmatrixkey) and [full or video range](https://developer.apple.com/documentation/accelerate/vimage_ypcbcrpixelrange). Missing matrix metadata defaults to BT.601. Use the copy route for other matrices, buffers with no IOSurface or a custom metallib without `fs_frames`. Use AVKit for player-managed color and HDR presentation.

## Authentication

`auth.capabilities(cap)` checks [LocalAuthentication](https://developer.apple.com/documentation/localauthentication/lacontext) without prompting. Install a channel. After an explicit user action call `auth.authenticate(win, channel, id, DeviceOwner, reason)` with a localized reason. Decode the matching reply with `auth.outcome(result)`. Proceed only on `Authenticated`. Device owner, biometrics, companion and combined policies depend on hardware and enrollment. One prompt can be active at a time. The app receives an outcome. macOS retains the actual credentials.

For account authorization, add [`ui_login_darwin`](../ui_login_darwin/login.hirsel) with `authority: [Foreign, Random]`, grant `Foreign("local/ui_login_darwin@0/login/DarwinWebAuthentication")` and `Random`. The [consumer fixture](../ui_login_darwin/native/test-login.sh) shows a minimal manifest and request.

1. Choose a trusted HTTPS authorization endpoint, client id, scopes and pre-registered redirect. Use an app-specific reverse-domain scheme or a claimed HTTPS callback with the provider and Apple association configured. Use a distinct redirect per provider or require an issuer in `expected_issuer`.
2. Install a login channel. On a user action, `login.authorize` creates state, a [PKCE S256](https://www.rfc-editor.org/rfc/rfc7636) verifier and a nonce for OpenID Connect, then starts [ASWebAuthenticationSession](https://developer.apple.com/documentation/authenticationservices/aswebauthenticationsession). Keep `Pending` private.
3. Consume the matching reply with `login.finish(take pending, channel, id, take result)`. It checks the redirect, state and requested issuer. Exchange the code and verifier once at the trusted provider or your backend. Verify provider tokens, including the OpenID nonce where applicable, before relying on identity. Keep the code, verifier and callback out of logs. Follow [OAuth for native apps](https://www.rfc-editor.org/rfc/rfc8252) and the [security best current practice](https://www.rfc-editor.org/rfc/rfc9700).

The helper ends at the authorization code. Use [Google Sign-In](macos-apple-services.md#google-sign-in) for the Google SDK and [Keychain](macos-apple-services.md#keychain) for device-local secrets. The generic helper leaves token exchange to the app and does not implement a loopback redirect.

## Input and accessibility

`host.set_trackpad_gestures(win, true)` opts into `Trackpad` events with position, deltas, phase, momentum and modifiers. Rotation is clockwise in radians. Precision pans and magnification then go to the app through that signal. Keep the default wheel behavior for ordinary scrolling. `host.watch_keyboard(win, true)` adds `PhysicalKey` events with a macOS scan code, logical shortcut code and press, repeat, release or modifier phases. Continue to obtain text from the input method. Embedded views receive their own AppKit input.

Use `host.keyboard_mapping(win, scan_code)` for shortcut labels. It queries [AppKit’s current layout](https://developer.apple.com/documentation/appkit/nsevent/characters(byapplyingmodifiers:)) for the plain, Shift, Option, Shift–Option and Command characters. Some keys produce control characters or no text. Look up the mappings again when `SettingsChanged` arrives. Logical shortcuts prefer letters and digits, including Shift digits on AZERTY. Non-Latin layouts can supply Latin Command keys and otherwise fall back to ANSI positions. A release uses the logical key from its press, even if the layout changed.

Use `safe_area` for content insets, `announce` for a short localized accessibility message, `haptic` for a supported trackpad pattern and `alert_sound` for the system alert. `request_quit` follows normal window close negotiation. `SemAdjust(decrement, increment)` names the two button keys that activate a range's steps. The [slider implementation](../ui_widgets/controls.hirsel) demonstrates using the same actions for VoiceOver and pointer users.

An assistive client can read a text range, change the [selection](https://developer.apple.com/documentation/appkit/nsaccessibilityprotocol/accessibilityselectedtextrange()) or [replace text](https://developer.apple.com/documentation/appkit/nsaccessibilityprotocol/setaccessibilityselectedtext(_:)) in a focused built-in field. The changes pass through the same editor and `SigTextChanged` path as keyboard edits. Selection is available in read-only fields. Disabled fields, active compositions, invalid ranges and stale requests are rejected. Native form fields use AppKit's own accessibility behavior.

## Signing and privacy

Pyra keeps `[macos.info]` keys separate from `[macos.entitlements]`. It passes the latter to codesign only when specified. Quote dotted keys. For example, a sandboxed app that opens and remembers read-only files could use

```toml
[macos]
native_services = true
resources = ["PrivacyInfo.xcprivacy"]

[macos.entitlements]
"com.apple.security.app-sandbox" = true
"com.apple.security.files.user-selected.read-only" = true
"com.apple.security.files.bookmarks.app-scope" = true
```

Choose the entitlements, signing identity, associated domains, usage strings and provisioning profile for the app. For entitlements that require an [Apple provisioning profile](https://developer.apple.com/documentation/technotes/tn3125-inside-code-signing-provisioning-profiles), set `provisioning_profile = "Dev.provisionprofile"` under `[macos]`. Pyra reads this file relative to the app package and embeds the bytes in `Contents/embedded.provisionprofile` before signing. It does not create, renew or validate your profile. Keep the file out of source control. A sandboxed app may also need outgoing network or printing entitlements. A Hirsel grant and a macOS entitlement are separate checks. Pyra signs the bundle with the requested settings. It does not enroll a developer team, provision capabilities or notarize a build.

Review Apple's [required reason APIs](https://developer.apple.com/documentation/bundleresources/describing-use-of-required-reason-api) for the actual app and its dependencies. The [preview manifest](../examples/native_darwin/PrivacyInfo.xcprivacy) covers that example's use of defaults, file metadata and timing. Review reasons again when adding services or changing what leaves the device.

## Write a native plugin

Use [hirsel_plugin.h](../ui_host_darwin/native/hirsel_plugin.h) as the public C interface. [ui_login_darwin](../ui_login_darwin) is a separate package using only the public plugin interface. Its [manifest](../ui_login_darwin/hirsel.hcfg), [archive build](../ui_login_darwin/native/build.sh), [factory](../ui_login_darwin/native/darwin_login.c) and [Hirsel wrapper](../ui_login_darwin/login.hirsel) show the complete pattern.

The window archive owns the sole `Initial` lane. An optional `Any` archive exposes a grant-gated registration function. It registers a static factory and returns an integer handle. `host.install_plugin` calls that factory on the initial thread with the window id, channel and borrowed options. Only the native host handles AppKit pointers.

### Generate typed bindings

Use [macos-bindings](../tools/pyra/macos-bindings) when the same message would otherwise be encoded by hand twice. It reads a local JSON schema using Python 3 and writes Hirsel calls and decoders plus a C header with typed handlers, replies and events. It uses Hirsel’s plugin protocol. The output is specific to Hirsel and Darwin. Flutter’s [Pigeon](https://pub.dev/packages/pigeon) and React Native’s [Codegen](https://reactnative.dev/docs/the-new-architecture/what-is-codegen) serve a similar role in their respective ecosystems.

From the repo root, regenerate or check the [browser authentication schema](../ui_login_darwin/login_bridge.json) with

```sh
tools/pyra/macos-bindings ui_login_darwin/login_bridge.json
tools/pyra/macos-bindings --check ui_login_darwin/login_bridge.json
```

For a new service, put a schema such as `search_api.json` in the package directory. The file stem names the generated module. Give each method a distinct positive `u32` id. Events have a separate set of ids. Use distinct lower-case snake case names across both. The field pairs give the wire order. An empty list means no arguments or an empty success. The optional byte limit applies separately to the request and its response. The default and maximum are 1 MiB.

```json
{
  "methods": [
    {
      "id": 1,
      "name": "find",
      "limit": 8192,
      "args": [["query", "String"], ["case_sensitive", "bool"]],
      "result": [["count", "u32"]]
    }
  ],
  "events": [
    {"id": 1, "name": "progress", "fields": [["fraction", "f32"]]}
  ]
}
```

1. Run `tools/pyra/macos-bindings path/to/search_api.json`. Add `("search_api.hirsel", "search_api")` to the package’s sources. Its `mac` alias must refer to `ui_host_darwin`.
2. Include `native/search_api.h` from the plugin’s C source, with `ui_host_darwin/native` on the include path. Set `.invoke = search_api_invoke` in the descriptor. Implement `search_api_on_find(void *user, uint64_t ticket, search_api_find_args input)`. A callback can reply now or keep the ticket for later. The arguments are borrowed only during the call.
3. Return a result with `search_api_reply_find(ticket, (search_api_find_result){.count = count})` or use `hdarw_plugin_reply` with a nonzero status. Emit progress on the initial thread using `search_api_emit_progress(token, (search_api_progress_event){.fraction = fraction})`.
4. Send `search_api.send_find(win, channel, id, search_api.FindArgs(query: "notes", case_sensitive: false))`. Match a successful reply by channel and id before calling `search_api.decode_find(data)`. For events on this channel use `search_api.decode_progress(topic, data)`.

Supported fields are `bool`, `u32`, `u64`, `i64`, `f32`, `f64`, `String` and `Bytes`. Strings use UTF-8 and are borrowed NSString objects in the C handler. Byte spans use `HirselPluginBytes` with `data` and `size`. The generated decoder rejects short input, invalid UTF-8, invalid booleans and trailing bytes. Status 1 denotes invalid request data. The service handles business rules and authentication checks. Keep ids and field order stable or introduce a new method id when changing the schema.

See the [generated Hirsel module](../ui_login_darwin/login_bridge.hirsel), [native header](../ui_login_darwin/native/login_bridge.h) and [round-trip plugin](../tools/pyra/tests/bindings). The [binding test](../tools/pyra/test-bindings.sh) builds the example in a disposable workspace. It includes a complete package manifest, foreign registration and archive build.

### Use the byte interface directly

For a service with no view, the C part of an echo plugin is

```c
#include <stddef.h>
#include "echo_abi.h"       // hirsel inspect --foreign-header
#include "hirsel_plugin.h"

HIRSEL_ABI_TEXT

static void echo(void *user, uint64_t ticket, uint32_t method,
                 const uint8_t *bytes, uint64_t size) {
    (void)user;
    if (method == 1) hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_SUCCESS, bytes, size);
    else hdarw_plugin_reply(ticket, HIRSEL_PLUGIN_UNSUPPORTED, NULL, 0);
}

static uint32_t install(uint32_t window, uint32_t channel,
                        const uint8_t *options, uint64_t size) {
    (void)options;
    if (size) return 0;
    HirselPluginV1 plugin = {.invoke = echo};
    return hdarw_register_plugin_v1(window, channel, &plugin) != 0;
}

uint32_t echo_register(void) {
    return hdarw_register_factory_v1(install);
}
```

Pair `symbols: "echo_"` with a foreign declaration `pub fn register(cap: Foreign[echo.DarwinEcho]) -> u32` in `echo_native`. Define the opaque type in `echo`. The wrapper can install and call the service as follows.

```hirsel
pub opaque type DarwinEcho {}

pub fn install(cap: Foreign[DarwinEcho], win: mac.host.DarwinWindow, channel: u32) -> bool waits {
    mac.host.install_plugin(win, echo_native.register(cap), channel, b"")
}

pub fn send(win: mac.host.DarwinWindow, channel: u32, id: u32, data: Bytes) -> bool waits {
    mac.host.call_plugin(win, channel, id, 1, data)
}
```

* Register at most 64 distinct factories per process. Registering the same function again returns the same handle. Pin each foreign archive and declare only its actual system imports. Link it into a program with the window host.
* The descriptor is copied. The host retains an optional, initially unattached NSView. A failed registration leaves ownership with the caller. A successful registration yields a nonzero token for events, frames and borrowing the live NSWindow. Never cache that window.
* `invoke` runs on the initial thread and borrows the input only until it returns. Copy data needed by asynchronous work. Call `hdarw_plugin_reply` from any thread with the opaque ticket. It copies bytes before returning. Duplicate and late replies are ignored. Only factory registration and reply are thread-safe.
* Use `hdarw_plugin_event` for best-effort notifications on the initial thread. Use `hdarw_plugin_frame` to publish a completed CVPixelBuffer there. Do not mutate a published buffer. Pass `NULL` to discard a pending frame when switching sources.
* `hdarw_plugin_url_handler_v1` can reserve one lower-case, reverse-domain callback scheme for a live plugin. The callback receives a borrowed NSURL. Return one for handled callbacks, zero to keep normal `OpenUrl` delivery. File and ordinary web URLs continue to the app. A failed factory rolls back its registration.
* The host invalidates a ticket before calling the optional `cancel` hook. In `dispose`, remove observers, stop work and release plugin state. Delayed callbacks should carry tickets or independently owned state and check the token on the initial thread before accessing a live view. A callback must never call back into Hirsel or retain a pointer into its memory.

## Verify changes

```sh
# Verify the checked-in native archive pins without rebuilding.
python3 ui_host_darwin/native/pin-archives.py

# Rebuild and repin only after changing native sources or declarations.
./ui_host_darwin/native/build.sh
./ui_login_darwin/native/build.sh
./ui_apple_darwin/native/build.sh

hirsel test --workspace . -j 1
./ui_host_darwin/native/test-desktop.sh
# Optional GPU resource validation, then instrument the C sources.
MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert ./ui_host_darwin/native/test-desktop.sh
./ui_host_darwin/native/test-desktop.sh --sanitize
./ui_host_darwin/native/test-services.sh
./ui_host_darwin/native/test-text.sh
./ui_login_darwin/native/test-login.sh
./ui_apple_darwin/tests/test-services.sh
./tools/pyra/test-bindings.sh
./tools/pyra/test-macos.sh
```

The tests use hidden windows, temporary bundles, disposable defaults, generated local media, a private pasteboard and intercepted authentication and print operations. The services fixture also checks the Foundation APIs in an executable without a window grant. The bundle test inspects the actual signed entitlements. Real account authorization, Touch ID, printer output, sandbox distribution and App Store transactions require separately configured environments.
