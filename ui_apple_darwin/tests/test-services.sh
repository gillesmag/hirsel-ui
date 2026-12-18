#!/usr/bin/env bash
# No system prompts or signing identities. The entire app, package and
# installed Pyra profile live in this fresh temporary directory.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
mkdir -p target
stage="$(mktemp -d "$root/target/apple-test.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
export HIRSEL="${HIRSEL:-$(command -v hirsel)}"
export PREFIX="$stage/prefix"
export HIRSEL_NO_RESIDENT=1
# Test the shipped interpreter even when CI or the developer uses newer Bash.
/bin/bash -euo pipefail <<'FEATURE_TEST'
. ui_apple_darwin/host/features.sh
HIRSEL_PHOTO_LIBRARY=false
apple_features ""
test "${#APPLE_FLAGS[@]}" = 0
HIRSEL_PHOTO_LIBRARY=true apple_features ""
test "${APPLE_FLAGS[*]}" = "-DHIRSEL_PHOTO_LIBRARY"
apple_features audio,hotkeys
test "${APPLE_FLAGS[*]}" = "-DHIRSEL_AUDIO -DHIRSEL_HOTKEYS -DHIRSEL_EXTRA_SERVICES"
for invalid in audio, audio,,camera camera,camera ,audio unknown; do
    if apple_features "$invalid" 2>/dev/null; then exit 1; fi
done
FEATURE_TEST
mode="--with-swift-services"
if [ "$#" -eq 0 ]; then set -- "$mode"; fi
swift_args=(-swift-version 6 -warnings-as-errors -parse-as-library)
app_args=(--bundle)
for flag in "$@"; do
    case "$flag" in
        --with-swift-services) ;;
        --with-google-sign-in) mode="$flag"; app_args+=(--google) ;;
        --with-photo-library) swift_args+=(-D HIRSEL_PHOTO_LIBRARY); app_args+=(--photos) ;;
        --with-device-services)
            # shellcheck source=ui_apple_darwin/host/features.sh
            . ui_apple_darwin/host/features.sh
            apple_features all
            swift_args+=(-D HIRSEL_ALL_TESTS "${APPLE_FLAGS[@]}")
            app_args+=(--devices)
            ;;
        *) echo "usage: $0 [--with-google-sign-in] [--with-photo-library] [--with-device-services]" >&2; exit 2 ;;
    esac
done
xcrun swiftc "${swift_args[@]}" \
    ui_apple_darwin/host/*.swift ui_apple_darwin/tests/*.swift -o "$stage/HostTests"
"$stage/HostTests"
"$root/tools/pyra/install.sh" "$@"
mkdir -p "$stage/work/consumer"
cp -R ui_core ui_edit ui_text ui_host_darwin ui_apple_darwin "$stage/work/"
cd "$stage/work"
cat >hirsel.hcfg <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "ui_apple_darwin", "consumer"],
    charge: Some(ChargeV1),
)
HCFG
cp ui_apple_darwin/tests/consumer.hirsel consumer/main.hirsel
cat >consumer/hirsel.hcfg <<'HCFG'
pkg_v1.Package(
    name: "local/apple_test", version: "0.1.0", min_hirsel: "0.5.2", charge: WorkspaceCharge,
    sources: [("main.hirsel", "main")],
    dependencies: [
        ("ui_core", Path(package: "local/ui_core", major: 0, path: "../ui_core", authority: [])),
        ("mac", Path(package: "local/ui_host_darwin", major: 0, path: "../ui_host_darwin", authority: [Foreign])),
        ("apple", Path(package: "local/ui_apple_darwin", major: 0, path: "../ui_apple_darwin", authority: [Foreign])),
    ],
    program: Some(Program(grants: Some([
        Foreign("local/ui_host_darwin@0/host/DarwinWin"),
        Foreign("local/ui_host_darwin@0/host/DarwinGpu"),
        Foreign("local/ui_apple_darwin@0/store/DarwinStore"),
        Foreign("local/ui_apple_darwin@0/keychain/DarwinKeychain"),
        Foreign("local/ui_apple_darwin@0/google/DarwinGoogleSignIn"),
        Foreign("local/ui_apple_darwin@0/photos/DarwinPhotos"),
        Foreign("local/ui_apple_darwin@0/camera/DarwinCamera"),
        Foreign("local/ui_apple_darwin@0/microphone/DarwinMicrophone"),
        Foreign("local/ui_apple_darwin@0/audio/DarwinAudio"),
        Foreign("local/ui_apple_darwin@0/screen/DarwinScreenCapture"),
        Foreign("local/ui_apple_darwin@0/location/DarwinLocation"),
        Foreign("local/ui_apple_darwin@0/bluetooth/DarwinBluetooth"),
        Foreign("local/ui_apple_darwin@0/contacts/DarwinContacts"),
        Foreign("local/ui_apple_darwin@0/calendar/DarwinCalendar"),
        Foreign("local/ui_apple_darwin@0/spotlight/DarwinSpotlight"),
        Foreign("local/ui_apple_darwin@0/icloud/DarwinICloud"),
        Foreign("local/ui_apple_darwin@0/hotkeys/DarwinHotKeys"),
    ]))),
)
HCFG
cat >consumer/pyra.toml <<TOML
[app]
name = "Swift Fixture"
identifier = "local.hirsel.swift-fixture-$(uuidgen)"
[macos]
swift_services = true
minimum_system_version = "26.0"
[macos.info]
LSUIElement = true
TOML
if [ "$mode" = --with-google-sign-in ]; then
    sed -i '' 's/^swift_services = true$/google_sign_in = true/' consumer/pyra.toml
    sed -i '' '/^\[macos.info\]/i\
url_schemes = ["com.googleusercontent.apps.123-fixture"]
' consumer/pyra.toml
    echo 'GIDClientID = "123-fixture.apps.googleusercontent.com"' >>consumer/pyra.toml
fi

# Gracefully missing without the app host.
"$HIRSEL" build consumer -o plain
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then ./plain; fi
app="target/bundle/macos/Swift Fixture.app"
exe="$app/Contents/MacOS/consumer"
lib="$app/Contents/Frameworks/libHirselAppleServices.dylib"
pyra="$PREFIX/bin/pyra"
if "$pyra" build consumer --no-register --no-sign >unsigned.log 2>&1; then
    echo "Expected unsigned Swift services to be refused" >&2
    exit 1
fi
grep -q 'requires signing' unsigned.log
"$pyra" build consumer --no-register
codesign --verify --strict --deep "$app"
codesign --verify --strict "$lib"
otool -L "$exe" >linked.txt
grep -q '@executable_path/../Frameworks/libHirselAppleServices.dylib' linked.txt
if [ "$mode" = --with-google-sign-in ]; then
    test -f "$app/Contents/Resources/HirselLicenses/GoogleSignIn-iOS.txt"
    # Check that signing preserved the whole bundle validated by the installer.
    bundle=GoogleSignIn_GoogleSignIn.bundle
    diff -qr "$PREFIX/share/pyra"/google-*/Resources/"$bundle" "$app/Contents/Resources/$bundle"
else
    test ! -e "$app/Contents/Resources/GoogleSignIn_GoogleSignIn.bundle"
fi
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$exe" "${app_args[@]}"; fi
if [ "$mode" = --with-google-sign-in ]; then
    # Compile the actual manual test app against the installed SDK. Its
    # --smoke branch only renders a hidden window and routes synthetic replies.
    mkdir "$stage/acceptance"
    (
        cd "$stage/acceptance"
        PYRA="$pyra" "$root/ui_apple_darwin/tests/create-acceptance.sh" test_services \
            "local.hirsel.test-$(uuidgen)" 123-fixture.apps.googleusercontent.com hirsel.fixture
        "$pyra" build test_services --no-register
        signed="target/bundle/macos/Test Services.app"
        "$pyra" doctor test_services --signed-app "$signed"
        if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$signed/Contents/MacOS/test_services" --smoke; fi
    )
fi

# An unexpected change to the installed library must fail the signing
# policy, even when the path and name are still correct.
lib_dir="$(find "$PREFIX/share/pyra" -name libHirselAppleServices.dylib -type f | head -1)"
printf 'changed' >>"$lib_dir"
if "$pyra" build consumer --no-register >changed.log 2>&1; then
    echo "Unexpected signature for changed host" >&2
    exit 1
fi
grep -q 'Exec grant' changed.log
codesign --verify --strict --deep "$app"
test ! -e "target/bundle/macos/.Swift Fixture.pyra"
echo "Swift services bundle tests passed."
