# macOS device and account services

Use [`ui_apple_darwin`](../ui_apple_darwin) when a Hirsel app needs to interact with a device or system service. Keep the controls, permission explanations and presentation state in Hirsel. For an embedded map or document use [specialized views](macos-apps.md#embed-a-map). MapKit works independently of Core Location.

## Choose a host and grant

For a voice note app, install the two extensions you need, then select those same plugins in the app. Use a purpose description that actually describes your app.

```sh
./tools/pyra/install.sh --with-apple-services=microphone,audio
pyra create voice_notes --platform macos --sandbox --features microphone,audio \
    --usage 'microphone=Record a voice note when you press Record.'
cd voice_notes
pyra doctor
pyra run --smoke
```

This creates a starter and wires the services. Implement the recording UI in `app/app.hirsel`. Installing or registering the channels does not request microphone access. A linked service, a Hirsel grant, the app’s signed entitlements and the user’s permission are separate requirements.

* The [installer](../tools/pyra/install.sh) builds the selected extensions into the Swift host. `--with-device-services` includes all eleven for development. `--with-google-sign-in` builds the Google variant. Add `--with-swift-services` alongside it to build both variants. Each variant includes the base [Swift services](macos-apple-services.md).
* `[macos].plugins` supplies the app’s feature list. Run `pyra sync` after editing it in a generated project. `pyra doctor` checks the installed profile, grants, declared usage strings and app settings. It cannot grant permissions or determine whether the user will allow a request.
* In a hand-written package set `swift_services = true`, add `local/ui_apple_darwin` with `authority: [Foreign]`, and use the exact [manifest grants](../ui_apple_darwin/tests/test-services.sh) and [typed main parameters](../ui_apple_darwin/tests/consumer.hirsel). For example, `Foreign("local/ui_apple_darwin@0/microphone/DarwinMicrophone")` corresponds to `Foreign[apple.microphone.DarwinMicrophone]`. Install on a nonzero channel once per window.

## Request and reply pattern

1. After `plugins.open`, call `apple.microphone.check_access(window.win, plugins.MICROPHONE, 1)`. A return value of false means no reply will arrive.
2. On `SigDesktop(PlatformReply(channel, id, result: take result))` match the originating window, channel and request ID. Decode access with `apple.service.access(take result)`. If the result is `NotDetermined`, explain why the app needs the microphone. Offer `request_access` on a deliberate user action. Handle denial, restrictions, missing configuration and unavailable hardware separately. Never issue repeated permission requests from a redraw.
3. When authorized and the user selects Record, call `apple.microphone.start(window.win, plugins.MICROPHONE, 2, 60)`. To finish early, call `apple.microphone.stop(window.win, plugins.MICROPHONE, 3)`. The stop request has its own completion. The **original start request** receives the final `apple.capture.item` result. Use `mac.host.cancel_plugin_call(window.win, plugins.MICROPHONE, 2)` to discard the in-progress recording.
4. Read the resulting bytes in chunks and release the revision. Do not log the data. Update the UI using app state. [`service.Failure`](../ui_apple_darwin/service.hirsel) covers cancellation, access, capacity, malformed replies, conflicts and other errors. `service.complete` decodes an empty success and `service.payload` returns bytes.

## App configuration

The table gives the keys used by the [runtime preflight](../ui_apple_darwin/host/Device.swift) and [Pyra](../tools/pyra/project/checks.py). Usage strings go in `[macos.info]`. Entitlements in the last two columns are relative to `com.apple.security.` and belong in `[macos.entitlements]` as quoted, fully qualified keys. Enable the applicable columns for your signed app. The starter can populate both with `--sandbox`. Review them when you change features.

| Feature | Usage description | App Sandbox | Hardened runtime |
| --- | --- | --- | --- |
| `camera` | `NSCameraUsageDescription` | `device.camera` | `device.camera` |
| `microphone` | `NSMicrophoneUsageDescription` | `device.microphone` | `device.audio-input` |
| `location` | `NSLocationUsageDescription` | `personal-information.location` | `personal-information.location` |
| `bluetooth` | `NSBluetoothAlwaysUsageDescription` | `device.bluetooth` | — |
| `contacts` | `NSContactsUsageDescription` | `personal-information.addressbook` | `personal-information.addressbook` |
| `calendar` | `NSCalendarsWriteOnlyAccessUsageDescription` for add-only or `NSCalendarsFullAccessUsageDescription` for reads | `personal-information.calendars` | `personal-information.calendars` |

Apple documents [capture authorization](https://developer.apple.com/documentation/avfoundation/requesting-authorization-to-capture-and-save-media), the [sandbox microphone entitlement](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.device.microphone), [audio input for hardened apps](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.device.audio-input) and [macOS location descriptions](https://developer.apple.com/documentation/bundleresources/information-property-list/nslocationusagedescription). For an add-only calendar app, replace the generated full-access purpose with the write-only description and use the write-only API. Supply both descriptions if your app genuinely offers both actions.

## Media

| Plugin and module | Operation and result |
| --- | --- |
| [`camera`](../ui_apple_darwin/camera.hirsel) | `photo` captures one JPEG from the default camera through [AVCapturePhotoOutput](https://developer.apple.com/documentation/avfoundation/avcapturephotooutput). The reply is a capture item. |
| [`microphone`](../ui_apple_darwin/microphone.hirsel) | `start` records 1–600 seconds of mono AAC in M4A with [AVAudioRecorder](https://developer.apple.com/documentation/avfaudio/avaudiorecorder). `stop` finishes early. |
| [`screen`](../ui_apple_darwin/screen.hirsel) | `start` presents [the system content picker](https://developer.apple.com/documentation/screencapturekit/sccontentsharingpicker) from the visible key window. [SCRecordingOutput](https://developer.apple.com/documentation/screencapturekit/screcordingoutput) records up to 300 seconds of silent MPEG-4. Handle cancellation, start failure and the original start reply. |
| [`audio`](../ui_apple_darwin/audio.hirsel) | [AVAudioPlayer](https://developer.apple.com/documentation/avfaudio/avaudioplayer) plays app-provided data. `play` accepts up to 1 MiB. For larger clips call `begin_upload`, `append` at increasing offsets in chunks up to 1,048,572 bytes and `play_upload`. Use `pause`, `resume`, `seek`, `query` and `stop`. Decode state and events with `state` and `event`. |

[`capture.Item`](../ui_apple_darwin/capture.hirsel) holds a revision, content type, size and duration. Each channel keeps the most recent successful result, up to 64 MiB. A long or high-resolution recording can exceed the limit before the selected duration. `read_chunk` takes an offset and a count up to 1 MiB. Consume bytes with `service.payload` or `capture.append_chunk` and release the item with `capture.release`. No temporary file path is returned. A second successful capture invalidates an older revision.

## Location, Bluetooth, contacts and calendar

* [`location`](../ui_apple_darwin/location.hirsel) uses [Core Location](https://developer.apple.com/documentation/corelocation/cllocationmanager/requestlocation()) for one foreground fix. Decode `locate` with `fix` and check the reported accuracy and timestamp before using `coordinate` in a map.
* [`bluetooth`](../ui_apple_darwin/bluetooth.hirsel) uses [Core Bluetooth](https://developer.apple.com/documentation/corebluetooth/cbcentralmanager/scanforperipherals(withservices:options:)). `nearby` scans for a specific advertised service UUID for 1–15 seconds. `accessories` returns up to 50 name, signal and token records. Use a selected token with `read` for one characteristic of that service. The connection is released after reading. `forget` or a new search invalidates prior tokens.
* [`contacts`](../ui_apple_darwin/contacts.hirsel) uses [CNContactStore](https://developer.apple.com/documentation/contacts/cncontactstore). `search` takes a nonempty name and a limit of 1–50. `matches` decodes identifiers, names, organization and up to eight email addresses and phone numbers per match. A restricted selection may yield fewer results.
* [`calendar`](../ui_apple_darwin/calendar.hirsel) uses EventKit. `check_write` and `request_write` are for [adding events](https://developer.apple.com/documentation/eventkit/ekeventstore/requestwriteonlyaccesstoevents(completion:)). `Limited` indicates write-only access. Use `create` for a confirmed, nonrecurring timed event in the default calendar. Use `check_access` and `request_access` for [full access](https://developer.apple.com/documentation/eventkit/ekeventstore/requestfullaccesstoevents(completion:)). `query` accepts an interval in Unix milliseconds of up to 366 days and a limit of 1–200 events. Decode replies with `events`.

## Search and shortcuts

[`spotlight`](../ui_apple_darwin/spotlight.hirsel) indexes individual app-approved items in [Core Spotlight](https://developer.apple.com/documentation/corespotlight/cssearchableindex). Use an opaque, stable identifier, title, summary, up to 16 keywords and a lifetime of 1–365 days. Respect the user’s choice about what may appear in search. `remove` deletes an entry and `clear` clears only the Hirsel domain. On selection, the [host](../ui_host_darwin/native/darwin_transfer.h) validates the [activity type](https://developer.apple.com/documentation/corespotlight/cssearchableitemactiontype) and prefix and emits `SigDesktop(SpotlightItem(id))`. Resolve it against current app state, including on cold launch.

[`hotkeys`](../ui_apple_darwin/hotkeys.hirsel) registers specific global shortcuts with [HIToolbox](../ui_apple_darwin/host/HotKeys.swift). Use a nonzero action ID, a macOS virtual key position and at least one of Command, Control or Option. Shift is optional. `PlatformEvent` uses the action as its topic. Each channel supports up to 64 bindings. Handle conflicts, offer a way to disable shortcuts and remove them with `unregister` or `clear`. The service unregisters on disposal. Ordinary window shortcuts belong in `mac.app.menus`.

## iCloud and CloudKit

[`icloud`](../ui_apple_darwin/icloud.hirsel) exposes two independent workflows. Configure an Apple signing identity, a matching provisioning profile and concrete entitlement values. Pyra does not substitute Xcode build variables. Use a development container while testing.

* For [key-value storage](https://developer.apple.com/documentation/foundation/nsubiquitouskeyvaluestore), provision [`com.apple.developer.ubiquity-kvstore-identifier`](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.developer.ubiquity-kvstore-identifier). `check_store` verifies configuration. Keys can use up to 48 UTF-8 bytes and values up to 64 KiB. `set` completes after a local write. Other devices receive changes asynchronously. Enable `watch` and reread the keys you need on a `CHANGED` event. Missing keys and empty values are distinct.
* For [CloudKit private records](https://developer.apple.com/documentation/cloudkit/ckcontainer/privateclouddatabase), include `CloudKit` in [`com.apple.developer.icloud-services`](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.developer.icloud-services) and the concrete container in `com.apple.developer.icloud-container-identifiers`. `check_account` returns the account state. The [Swift host](../ui_apple_darwin/host/ICloud.swift) uses `HirselItem` records with a `payload` field up to 512 KiB. `fetch` and `save` return bytes and a [change tag](https://developer.apple.com/documentation/cloudkit/ckrecord/recordchangetag). Save with an empty tag to create or with the last observed tag to update. On `Conflict`, fetch again and merge. Confirm `delete` with the user because it deletes by name without a change-tag condition.

Both workflows prefix keys or record names with `hirsel.ui.v1.`. The service exposes neither public databases nor arbitrary file paths. See [verification](macos-verification.md) for what runs in CI and what needs an authorized device or account.
