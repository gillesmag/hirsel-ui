# Verify Hirsel apps on macOS

## Automated checks

From the repository root on Apple Silicon with Xcode and a packaged Hirsel toolchain, run

```sh
tools/ci/macos.sh
tools/ci/macos.sh --require-metal --with-google
```

The first command detects Metal. The second requires a working GPU and fetches the [pinned Google dependencies](../ui_apple_darwin/host/google/Package.resolved). `--without-metal` forces the headless path. Set `HIRSEL_VISUAL_RESULTS` to an output directory to keep the example renders. By default all stages use temporary paths.

The [macOS CI job](../.github/workflows/ci.yml) runs on an [Apple Silicon macos-26 runner](https://docs.github.com/en/actions/reference/runners/github-hosted-runners). The [0.5.2-pre release](https://github.com/hirsel-lang/hirsel/releases/tag/v0.5.2-pre) provides Linux binaries. The job builds the macOS compiler and Darwin kit using [the installer from the release commit](https://github.com/hirsel-lang/hirsel/blob/6649bdd77d222d09036284ebf148b7aa8a4bd7ba/tools/install-cargo-toolchain.sh). It uses the project lock and runs the same [local script](../tools/ci/macos.sh).

| Check | Coverage |
| --- | --- |
| [Archive verification](../tools/ci/verify-darwin.sh) | Verify all three Darwin packages against their manifests. Rebuild the 33 native archives in a temporary workspace and require a byte match. |
| [App bundle tests](../tools/pyra/test-macos.sh) | Inspect linked symbols in Preview, Atlas and Notes. The AppKit control wrappers must appear only in the opt-in test fixture. Atlas must include MapKit, PDFKit and Quick Look providers. Notes must use the base host. |
| [AppKit harness](../ui_host_darwin/native/test-desktop.sh) | Hidden windows, input, menus, accessibility, sheet and document lifetimes, scoped selections, native views and event routing. Run the linked archives and the C sources instrumented with AddressSanitizer and UndefinedBehaviorSanitizer. |
| [Swift service fixtures](../ui_apple_darwin/tests/test-services.sh) | Request validation, permission configuration, cancellation, service replies and packaging. With Google enabled, build the manual test app and exercise its synthetic checks on a Metal Mac. |
| [Pyra project tests](../tools/pyra/test-project.sh) | Create, sync and rollback, installation and archive integrity, profile checks, signed-app comparisons, preview restart after valid edits, local release ZIP, extraction and signature checks. [Notarization tests](../tools/pyra/tests/test_project.py) replace the submitter with a test double. |
| [Notes scenes](../examples/gpu_diff_darwin/notes.hirsel) | Compare a wide window, compact window and Settings with [reviewed CPU renders](../tools/ci/goldens). With Metal available, compare GPU and CPU rendering separately and run hidden app launches. |

The [baseline comparator](../tools/ci/compare-notes.swift) checks dimensions and compares local color averages in 16×16 tiles. It flags a scene when more than 2% of tiles diverge or mean local difference exceeds 1.5 levels. Inspect the new scene and the diff before changing a baseline. The CPU images cover the Hirsel-rendered UI. AppKit overlays have direct native tests in [`surface_test.h`](../ui_host_darwin/native/surface_test.h).

For Metal validation run `MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert ui_host_darwin/native/test-desktop.sh`. ASan can warn about a no-return call when switching stacks for the AppKit loop. The interactive [pointer](../ui_host_darwin/native/test-pointer.sh) and [frame trace](../ui_host_darwin/native/test-trace.sh) scripts need an unlocked, unobscured desktop. CI checks their builds only.

## Manual service checks

Use a separate development bundle identifier, authorized test accounts, a Google macOS OAuth client and a test StoreKit product. The helper creates a new project in the working directory. It does not configure signing or launch the app.

```sh
./tools/pyra/install.sh --with-google-sign-in
./ui_apple_darwin/tests/create-acceptance.sh service_checks \
    dev.example.service-checks 123-example.apps.googleusercontent.com dev.example.test-item
cd service_checks
pyra run --smoke
```

Use your own identifiers for live tests. The default ad hoc build is suitable for the hidden startup check. The [test UI](../ui_apple_darwin/tests/acceptance.hirsel) registers channels, draws a hidden window and routes synthetic authentication replies in `--smoke` mode.

For interactive checks, open the generated `pyra.toml`, set `signing_identity` to your Apple Development identity and supply a matching `provisioning_profile`. Use the actual profile prefix, app identifier and team identifier in the entitlements. List the app’s own application identifier in `keychain-access-groups` as required by [Google’s macOS setup](https://developers.google.com/identity/sign-in/ios/start-integrating). The helper writes the reversed client scheme. Keep signing keys, profiles, test account data and tokens out of source control.

```sh
pyra doctor
pyra build --no-register
pyra doctor --signed-app "target/bundle/macos/Service Checks.app"
pyra run
```

`doctor --signed-app` verifies the code signature, compares signed entitlements and bundle inputs with the app configuration, and checks the embedded Swift host when present. It compares the embedded profile’s bytes. Suitability for an account or service still requires a live test. Review [Apple’s provisioning guidance](https://developer.apple.com/documentation/technotes/tn3125-inside-code-signing-provisioning-profiles) and test the signed app on the target Mac.

Each button starts one action. No automated test clicks these buttons.

| Action | Expected result |
| --- | --- |
| Touch ID | Cancel first, then authenticate on an enrolled Mac. The UI distinguishes cancellation, unavailability and success. |
| Pick and release one image | Cancel or select a test image. A selected item is released without showing its name or requesting full library access. |
| Look up a StoreKit product | Use a sandbox product for the development app. The UI reports whether the product was found. There is no purchase or transaction-finishing action. Exercise purchase, restore and delivery in a dedicated [StoreKit test environment](https://developer.apple.com/documentation/storekittest/sktestsession). |
| Check the test Keychain entry | Reads only `acceptance-probe` in the test app’s own group. An absent key is a successful lookup. Existing values remain private and unchanged. |
| Sign in with Google | Test cancellation and a complete browser redirect with a test account. Sign out in the test app afterward. No tokens or user identifiers are displayed or logged. A production backend must [verify identity](https://developers.google.com/identity/sign-in/ios/backend-auth). |

For [device services](macos-device-services.md), use a development app with only the features under test. Exercise denial and cancellation before granting access. Use a test calendar, contact, BLE peripheral or iCloud development container you control. Check that closing the window stops active work, invalidates temporary tokens, releases previews and unregisters shortcuts. Verify a second CloudKit write with a stale tag reports `Conflict`. Remove test records and indexed items when finished.

## Distribution

A local archive test uses ad hoc signing. From an app directory with `signing_identity = "-"` or no signing override, run

```sh
pyra distribute --ad-hoc --dry-run
pyra distribute --ad-hoc
cd target/distribution
shasum -c "My App-local.zip.sha256"
```

`pyra distribute` stages a release independently of regular builds. It checks signatures before export and again after extraction. Local archives have a `-local` suffix. An ad hoc Swift library has no team identity for library validation, so local Swift-hosted archives omit hardened runtime. A local ZIP cannot establish Developer ID compatibility.

To distribute outside the Mac App Store, follow [Apple’s signing process](https://developer.apple.com/documentation/xcode/creating-distribution-signed-code-for-the-mac). Configure a Developer ID Application identity and matching entitlements and profile as required. The release path requests hardened runtime and timestamps for the embedded host and app. It rejects debug access. Check the plan first.

```sh
pyra distribute --dry-run
pyra distribute
```

The second command signs and exports locally. No notarization upload occurs. To submit, use an existing [notarytool Keychain profile](https://developer.apple.com/documentation/security/customizing-the-notarization-workflow). The final command below **sends the signed archive to Apple**.

```sh
pyra distribute --notarize --keychain-profile my-notary-profile --dry-run
pyra distribute --notarize --keychain-profile my-notary-profile
```

Pyra waits for acceptance, staples and validates the ticket, runs `syspolicy_check distribution`, repackages the app, extracts it and validates the signed result and ticket. Keep the ZIP with its `.sha256` file. The tool does not publish an app, manage developer accounts, create profiles or upload to the Mac App Store.
