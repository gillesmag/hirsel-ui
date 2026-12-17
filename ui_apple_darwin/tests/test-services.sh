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
mode="--with-swift-services"
if [ "$#" -eq 0 ]; then set -- "$mode"; fi
swift_args=(-swift-version 6 -warnings-as-errors -parse-as-library)
app_args=(--bundle)
for flag in "$@"; do
    case "$flag" in
        --with-swift-services) ;;
        --with-google-sign-in) mode="$flag"; app_args+=(--google) ;;
        --with-photo-library) swift_args+=(-D HIRSEL_PHOTO_LIBRARY); app_args+=(--photos) ;;
        *) echo "usage: $0 [--with-google-sign-in] [--with-photo-library]" >&2; exit 2 ;;
    esac
done
xcrun swiftc "${swift_args[@]}" \
    ui_apple_darwin/host/*.swift ui_apple_darwin/tests/HostTests.swift -o "$stage/HostTests"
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
./plain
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
    plutil -lint "$app/Contents/Resources/GoogleSignIn_GoogleSignIn.bundle/Contents/Resources/PrivacyInfo.xcprivacy"
else
    test ! -e "$app/Contents/Resources/GoogleSignIn_GoogleSignIn.bundle"
fi
"$exe" "${app_args[@]}"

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
