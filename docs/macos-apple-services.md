# Swift application services on macOS

[`ui_apple_darwin`](../ui_apple_darwin) connects the existing [window plugin API](macos-plugins.md) to Photos, StoreKit 2, the data protection Keychain and Google's native Sign-In SDK. Choose the app host first, then grant each service the app actually uses. For capture, playback, device access, iCloud, indexing and shortcuts see [device services](macos-device-services.md). For generated projects [Pyra](macos-apps.md#select-capabilities) infers the app settings from `[macos].plugins`.

| App needs | Install Pyra | App's `[macos]` setting |
| --- | --- | --- |
| MapKit, PDFKit, Quick Look, WebKit, AVKit and basic native services | `./tools/pyra/install.sh` | `native_services = true` |
| Apple frameworks plus the Photos picker, StoreKit 2 and Keychain | `./tools/pyra/install.sh --with-swift-services` | `swift_services = true` |
| Apple services plus authorized PhotoKit reads by local identifier | `./tools/pyra/install.sh --with-photo-library` | `swift_services = true` and a photo usage description |
| Apple services plus the Google SDK | `./tools/pyra/install.sh --with-google-sign-in` | `google_sign_in = true` |

Pass both `--with-swift-services` and `--with-google-sign-in` if different apps use the two hosts. The Google host alone fetches dependencies with Swift Package Manager. All profiles need the packaged Apple Silicon Hirsel compiler. Swift profiles also need Xcode with a Swift 6 macOS 26 SDK. Build with `pyra build path/to/app`. Run the signed `.app`, since the executable depends on its bundled library.

Use `apple` as the dependency alias for `local/ui_apple_darwin` with `authority: [Foreign]`. The [fixture manifest](../ui_apple_darwin/tests/test-services.sh) and [Hirsel consumer](../ui_apple_darwin/tests/consumer.hirsel) show the wiring, including handling unavailable services.

| Program grant | `main` parameter type |
| --- | --- |
| `Foreign("local/ui_apple_darwin@0/photos/DarwinPhotos")` | `Foreign[apple.photos.DarwinPhotos]` |
| `Foreign("local/ui_apple_darwin@0/store/DarwinStore")` | `Foreign[apple.store.DarwinStore]` |
| `Foreign("local/ui_apple_darwin@0/keychain/DarwinKeychain")` | `Foreign[apple.keychain.DarwinKeychain]` |
| `Foreign("local/ui_apple_darwin@0/google/DarwinGoogleSignIn")` | `Foreign[apple.google.DarwinGoogleSignIn]` |

Call the corresponding `install(cap, win, channel)` once, then use a fresh request id for each operation. A false result means the call could not start. Match `SigDesktop(PlatformReply(channel, id, result))` and pass `take result` to the decoder for that operation. `apple.service.complete` checks commands that return empty success. Closing the window or cancelling invalidates pending replies. A cancellation **cannot reverse a completed Keychain change, SDK sign-in or purchase**. Reconcile state when returning to the app.

## Photos

The [Photos service](../ui_apple_darwin/photos.hirsel) is optional. For a photo or movie in Finder, use [the regular file panel](macos-plugins.md#files-media-and-settings). The Photos service also works with the user's Photos library. The [system picker](https://developer.apple.com/documentation/photosui/phpickerviewcontroller) lets the user choose a specific item without giving the app [general library access](https://developer.apple.com/documentation/photokit/delivering-an-enhanced-privacy-experience-in-your-photos-app).

1. Install the Swift host and grant `photos.DarwinPhotos`. Call `apple.photos.install(cap, win, channel)` once.
2. On a user action, call `apple.photos.pick(win, channel, id, ImagesAndMovies, 16777216)`. Choose `Images` or `Movies` to narrow the picker. It needs a visible window with no attached sheet. Only one selection or asset load can run per channel at a time.
3. On the matching reply, call `apple.photos.item(take result)`. The returned `Item` holds the revision, display filename, type identifier, optional local identifier (empty when unavailable) and byte count. The filename is display metadata. Never use it as an authorized path.
4. Request up to 1 MiB per call with `apple.photos.read_chunk(win, channel, id, item, offset, count)`. Use a fresh request id for each chunk. For sequential reads choose `count` as the smaller of `MAX_CHUNK_BYTES` and `item.byte_count - offset`. On the reply, `apple.photos.append_chunk(mut bytes, item, offset, count, take result)` checks that the offset matches the accumulated data and returns true once complete. Pass the bytes of a complete image to `mac.images.register`. For streaming to an app sink, use `apple.service.payload(take result)` directly.
5. Call `apple.photos.release(win, channel, id, item)` when done. A successful replacement also releases the earlier item. A cancelled or failed selection leaves the prior one unchanged. A retired revision produces `NotFound`. Removing the plugin cancels transfers and discards its data.

The host reads the [temporary file representation](https://developer.apple.com/documentation/foundation/nsitemprovider/loadfilerepresentation(fortypeidentifier:completionhandler:)) while the provider owns it. The item stays in memory with the smaller of the requested limit and 64 MiB as a hard cap. Oversized selections return `Overflow`. Keep the requested limit appropriate to the app. For large movies use [the AVKit file workflow](macos-plugins.md#movie-playback-and-plugin-frames).

### Direct access by Photos identifier

This optional path is for apps that already have a Photos local identifier and need to read the original again. Install with `--with-photo-library`, or combine it with `--with-google-sign-in` for a Google app. The option includes the direct PhotoKit code in all Swift hosts selected by that installer invocation. Use a separate `PREFIX` for apps that need different profiles. The ordinary Swift and Google builds omit direct library access.

Add the app’s actual [`NSPhotoLibraryUsageDescription`](https://developer.apple.com/documentation/bundleresources/information-property-list/nsphotolibraryusagedescription) under `[macos.info]`. `check_access` and `request_access` return a one-byte status decoded by `photos.access(take result)`. Use `check_access` first. `NotLinked` and `MissingDescription` identify the two configuration failures. Only offer `request_access` on an explicit user action when the status is `NotDetermined`. Apple’s [library authorization API](https://developer.apple.com/documentation/photos/phphotolibrary/requestauthorization(for:handler:)) uses the read/write level for reads. The Hirsel service exposes no mutation or enumeration methods.

With `Authorized` or `Limited`, call `apple.photos.open_asset(win, channel, id, local_identifier, max_bytes, false)`. It looks up [the specific identifier](https://developer.apple.com/documentation/photos/phasset/fetchassets(withlocalidentifiers:options:)) and reads the [primary image or movie resource](https://developer.apple.com/documentation/photos/phassetresourcemanager/requestdata(for:options:datareceivedhandler:completionhandler:)). Set the last argument to true only to allow PhotoKit to download an iCloud original. Use the same `item`, `read_chunk` and `release` steps as for the picker. Under limited access a particular identifier can still be unavailable. Check permission again when resuming later.

## StoreKit 2

Configure your bundle, products and Apple In-App Purchase capability for [StoreKit](https://developer.apple.com/documentation/storekit/in-app-purchase). Install [`apple.store`](../ui_apple_darwin/store.hirsel) on a long-lived window as early as possible. It starts a [transaction listener](https://developer.apple.com/documentation/storekit/transaction/updates). Keep delivery idempotent and keyed by transaction id because several paths may report the same purchase.

| Command | Decoder and app responsibility |
| --- | --- |
| `can_make_payments` | `allowed` returns the device policy. |
| `query_products` | `products` returns the latest catalog. Request 1–100 distinct identifiers and show StoreKit’s localized name and `display_price`. Handle unavailable identifiers. |
| `purchase` | Start only after the user chooses a displayed product. Supply the product id and an optional UUID account token, using an empty string to omit it. `purchase_result` yields `Purchased(transaction)`, `Pending` or a failure including cancellation. A pending purchase may arrive later through the listener. |
| `entitlements` | `snapshot` returns [current entitlements](https://developer.apple.com/documentation/storekit/transaction/currententitlements). Apply product-specific rules, including revocation, expiration and upgrades. Non-renewing subscriptions need app-defined expiration handling. |
| `unfinished` | `snapshot` returns [unfinished transactions](https://developer.apple.com/documentation/storekit/transaction/unfinished), including undelivered consumables. Query at launch and when recovering from interruptions. |
| `restore` | Calls [AppStore.sync](https://developer.apple.com/documentation/storekit/appstore/sync()) and returns an entitlement snapshot. Use only after the user requests Restore Purchases because the system can prompt for credentials. |
| `finish` | After durable delivery, pass the decimal transaction id. The host checks it again against verified unfinished transactions before [finishing](https://developer.apple.com/documentation/storekit/transaction/finish()). Check `service.complete`. |

On `PlatformEvent` use `store.event(topic, take data)`. An `Updated` event contains a verified transaction. `VerificationFailed` carries no transaction. On `RefreshNeeded` or a lost event, reconcile again. Only StoreKit verification successes produce transaction records. Snapshots expose an `unverified` count. Never unlock content on an unverified, pending or failed result.

Transaction records include the signed JWS, environment, product, account token, original id, purchase time, expiration, revocation and upgrade flag. Keep the signed data private. For server-backed access, validate and reconcile on the server. Individual replies are limited to 1 MiB. A large snapshot can overflow. The adapter covers standard purchases and restores. Promotional offers, promotional codes, subscription management UI and historical transaction pagination are outside the current API.

## Keychain

[`apple.keychain`](../ui_apple_darwin/keychain.hirsel) operates on generic passwords. The [Swift implementation](../ui_apple_darwin/host/Keychain.swift) runs the blocking Security calls on a separate actor. It requests the [data protection Keychain](https://developer.apple.com/documentation/security/ksecusedataprotectionkeychain), selects the signed app’s [private access group](https://developer.apple.com/documentation/security/sharing-access-to-keychain-items-among-a-collection-of-apps), disables synchronization and uses [when-unlocked, this-device-only accessibility](https://developer.apple.com/documentation/security/ksecattraccessiblewhenunlockedthisdeviceonly). There is no group override, key enumeration, credential UI or fallback to disk.

Use `write(win, channel, id, key, data)` for upsert and `remove(win, channel, id, key)` for idempotent deletion. Check `service.complete`. For `read`, `keychain.value(take result)` distinguishes an absent item from an empty value, a locked keychain and missing entitlement. Keys must be 1–255 UTF-8 bytes without NUL. Values can hold up to 64 KiB. Returned bytes are ordinary application memory. Keep them out of telemetry, logs and preferences.

The app needs the provisioned `com.apple.application-identifier` entitlement. An ad hoc build without that identity returns `Denied` before doing a Keychain lookup. Pyra can [embed the app’s provisioning profile](macos-plugins.md#signing-and-privacy). It signs entitlements as supplied and performs no Xcode variable expansion.

## Google Sign-In

The optional [Google adapter](../ui_apple_darwin/google.hirsel) uses [GoogleSignIn-iOS 10.1.0](https://github.com/google/GoogleSignIn-iOS/releases/tag/10.1.0) on macOS. Follow Google's [Apple client setup](https://developers.google.com/identity/sign-in/ios/start-integrating) to provision the OAuth client, signing identity and Keychain access. Use an iOS-type client for this SDK. The desktop loopback client has different redirect rules.

The following excerpt shows where settings go. Replace every sample value, including the example application identifier prefix, with the values from the registered app and its provisioning profile. Configure sandbox network access if applicable.

```toml
[app]
name = "Example"
identifier = "com.example.editor"

[macos]
minimum_system_version = "26.0"
google_sign_in = true
signing_identity = "Apple Development: Example Developer (EXAMPLETEAM)"
provisioning_profile = "Dev.provisionprofile"
url_schemes = ["com.googleusercontent.apps.123-example"]

[macos.info]
GIDClientID = "123-example.apps.googleusercontent.com"

[macos.entitlements]
"com.apple.application-identifier" = "EXAMPLETEAM.com.example.editor"
"keychain-access-groups" = ["EXAMPLETEAM.com.example.editor"]
```

Set `GIDServerClientID` under `[macos.info]` if using a backend client. Keep client secrets off the device. The plugin checks that the reversed client id is registered before installing. It handles callbacks for that scheme during interactive sessions. Other URLs keep normal application delivery.

* Use `google.restore` for previous sign-in or `google.sign_in` from a visible window on a user action. Pass requested scopes and a fresh server nonce where applicable. Request additional access with `google.add_scopes`.
* Decode those three calls with `google.account`. Check the granted scopes. Use the resulting user id for a subsequent `refresh_tokens`, `sign_out` or explicit `disconnect`. `google.tokens` decodes refreshed credentials. `service.complete` checks sign-out and disconnect. Disconnect revokes access.
* Follow [Google’s backend verification guide](https://developers.google.com/identity/sign-in/ios/backend-auth) before relying on identity. An email or user id alone cannot authenticate a client. Keep tokens, authorization codes and callback URLs private.

## What ships and what was tested

Use the [signed test app](macos-verification.md#manual-service-checks) to test individual operations with a development identity and test accounts. Its automated path uses synthetic events and does not prompt.

The C [adapter archives](../ui_apple_darwin/native) remain pinned, one per grant. The [Swift host](../ui_apple_darwin/host) is a separate **trusted part of the signed application**, outside Hirsel's foreign archive checks. It is an explicit load dependency at `@executable_path/../Frameworks/libHirselAppleServices.dylib`. Pyra pins the installed host's pre-signing digest in its Exec policy, signs the inner library, then signs the app. No foreign archive loads a library by name. The ordinary profiles omit this dependency.

The Apple-only build rejects library constructors and Objective-C load hooks. The Google build links [locked Swift packages](../ui_apple_darwin/host/google/Package.resolved), includes their resource bundles and licenses, and checks their launch hooks. Two GTMSessionFetcher classes register background transfer handling when the app loads, before any Hirsel plugin call. Select the Google profile only in an app that accepts this SDK behavior. Review the SDK and its privacy manifests for your distribution.

```sh
hirsel test ui_apple_darwin -j 1
./ui_apple_darwin/tests/test-services.sh
./ui_apple_darwin/tests/test-services.sh --with-photo-library
# Fetches the pinned Google SDK and its dependencies.
./ui_apple_darwin/tests/test-services.sh --with-google-sign-in
```

The tests use a private installation, disposable app identity and hidden window. They check SHA-256 enforcement, signed embedding, callback routing, cancellation and graceful failures without credentials. Photos tests load a generated PNG through an actual item provider and simulate library authorization and asset reads. They leave the system picker and user library untouched. A memory-backed Keychain test checks the actual query attributes. A simulated store checks purchase states, verification failure, restore and explicit delivery. They do not authenticate a real account, access existing credentials or purchase products. Validate real sign-in, provisioned Keychain access and [StoreKit testing in Xcode](https://developer.apple.com/documentation/storekittest/sktestsession) with your own app configuration before release.
