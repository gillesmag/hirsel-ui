#!/usr/bin/env bash
# Build in a private prefix and workspace. Do not register apps, change an
# existing installation, use signing identities or launch a sandboxed app.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
mkdir -p target
stage="$(mktemp -d "$root/target/pyra-test.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
export HIRSEL="${HIRSEL:-$(command -v hirsel)}"
export PREFIX="$stage/prefix"
export HIRSEL_NO_RESIDENT=1
"$root/tools/pyra/install.sh"
mkdir -p "$stage/work/examples"
cp -R ui_core ui_edit ui_text ui_widgets ui_host_darwin "$stage/work/"
cp -R examples/{native_darwin,notes_app,desktop_darwin,atlas_darwin} "$stage/work/examples/"
cd "$stage/work"
mkdir controls
cp ui_host_darwin/native/control_test.hirsel controls/main.hirsel
cat >controls/hirsel.hcfg <<'HCFG'
pkg_v1.Package(
    name: "local/test_controls", version: "0.1.0", min_hirsel: "0.5.2", charge: WorkspaceCharge,
    sources: [("main.hirsel", "main")],
    dependencies: [
        ("std", Toolchain(package: "std", major: 1, authority: [])),
        ("ui_core", Path(package: "local/ui_core", major: 0, path: "../ui_core", authority: [])),
        ("mac", Path(package: "local/ui_host_darwin", major: 0, path: "../ui_host_darwin", authority: [Foreign])),
    ],
    program: Some(Program(grants: Some([
        Foreign("local/ui_host_darwin@0/host/DarwinWin"),
        Foreign("local/ui_host_darwin@0/host/DarwinGpu"),
        Foreign("local/ui_host_darwin@0/controls/DarwinControls"),
    ]))),
    build: Some(Build(root_limit: Some(268435456))),
)
HCFG
cat >hirsel.hcfg <<'HCFG'
pkg_v1.Workspace(
    members: ["controls", "ui_text", "ui_edit", "ui_core", "ui_widgets", "ui_host_darwin",
              "examples/native_darwin", "examples/notes_app", "examples/desktop_darwin", "examples/atlas_darwin"],
    charge: Some(ChargeV1),
)
HCFG
"$HIRSEL" build controls -o check-controls
# Only the explicitly opted-in fixture should link ordinary AppKit controls.
nm -gU check-controls >controls.symbols
grep -q ' _hdarc_register$' controls.symbols
check_hirsel_controls() {
    nm -gU "$1" >app.symbols
    if grep -q ' _hdarc_' app.symbols; then
        echo "$1 linked the optional AppKit control wrappers." >&2
        exit 1
    fi
}
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then ./check-controls; fi
app="target/bundle/macos/Hirsel Preview.app"
exe="$app/Contents/MacOS/native_darwin"
"$PREFIX/bin/pyra" build examples/native_darwin --no-register
codesign --verify --strict "$app"
check_hirsel_controls "$exe"
grep -q ' _hdarm_register$' app.symbols
plutil -lint "$app/Contents/Info.plist" "$app/Contents/Resources/PrivacyInfo.xcprivacy"
cmp examples/native_darwin/guide.html "$app/Contents/Resources/guide.html"
test ! -e "$app/Contents/embedded.provisionprofile"
otool -L "$exe" >full.txt
for fw in WebKit AVKit AuthenticationServices PDFKit UserNotifications MapKit QuickLookUI; do
    grep -q "/$fw.framework/" full.txt
done
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$exe" --smoke; fi

# Fail after staging begins. The previous signed bundle must survive.
mv examples/native_darwin/guide.html guide.html
if "$PREFIX/bin/pyra" build examples/native_darwin --no-register >no-resource.txt 2>&1; then
    echo "Missing resource was accepted." >&2
    exit 1
fi
mv guide.html examples/native_darwin/guide.html
codesign --verify --strict "$app"
cmp examples/native_darwin/guide.html "$app/Contents/Resources/guide.html"
test ! -e "target/bundle/macos/.Hirsel Preview.pyra"

# Check the regular link profile and signed entitlements independently.
sed -i '' '/^native_services =/d' examples/native_darwin/pyra.toml
cat >>examples/native_darwin/pyra.toml <<'TOML'

[macos.entitlements]
"com.apple.security.app-sandbox" = true
"com.apple.security.files.user-selected.read-only" = true
TOML
"$PREFIX/bin/pyra" build examples/native_darwin --no-register
codesign --verify --strict "$app"
codesign -d --entitlements - --xml "$app" >signed.plist
python3 - "$app/Contents/Info.plist" <<'PY'
import plistlib, sys
from pathlib import Path
assert plistlib.loads(Path("signed.plist").read_bytes()) == {
    "com.apple.security.app-sandbox": True,
    "com.apple.security.files.user-selected.read-only": True,
}
assert "com.apple.security.app-sandbox" not in plistlib.loads(Path(sys.argv[1]).read_bytes())
PY
otool -L "$exe" >plain.txt
if grep -q '/WebKit.framework/' plain.txt; then
    echo "The primary compiler picked up the optional link profile." >&2
    exit 1
fi

# Test profile placement with opaque bytes. Never sign, register or run
# this fixture. A missing input must leave the preceding bundle intact.
sed -i '' '/^\[macos\]$/a\
provisioning_profile = "profile.provisionprofile"
' examples/native_darwin/pyra.toml
if "$PREFIX/bin/pyra" build examples/native_darwin --no-sign --no-register >missing.txt 2>&1; then
    echo "Missing provisioning profile was accepted." >&2
    exit 1
fi
grep -q 'cannot read provisioning profile' missing.txt
codesign --verify --strict "$app"
printf 'surrogate\0profile\n' >examples/native_darwin/profile.provisionprofile
"$PREFIX/bin/pyra" build examples/native_darwin --no-sign --no-register
cmp examples/native_darwin/profile.provisionprofile "$app/Contents/embedded.provisionprofile"
test ! -e "$app/Contents/Resources/profile.provisionprofile"
for example in desktop_darwin atlas_darwin; do
    "$PREFIX/bin/pyra" doctor "examples/$example"
    "$PREFIX/bin/pyra" build "examples/$example" --archive
    title="Hirsel Notes"
    if [ "$example" = atlas_darwin ]; then title="Hirsel Atlas"; fi
    bundle="target/distribution/bundle/macos/$title.app"
    codesign --verify --strict --deep "$bundle"
    check_hirsel_controls "$bundle/Contents/MacOS/$example"
    if [ "$example" = atlas_darwin ]; then
        for symbol in hdarm_register hdarvi_pdf hdarvi_quick_look; do
            grep -q " _$symbol$" app.symbols
        done
    else
        otool -L "$bundle/Contents/MacOS/$example" >notes-libraries.txt
        if grep -Eq '/(MapKit|PDFKit|QuickLookUI|WebKit|AVKit)\.framework/' notes-libraries.txt; then
            echo "Notes linked an unused specialized view framework." >&2
            exit 1
        fi
    fi
    plutil -lint "$bundle/Contents/Info.plist" "$bundle/Contents/Resources/PrivacyInfo.xcprivacy"
    if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$bundle/Contents/MacOS/$example" --smoke; fi
done
echo "Pyra bundle tests passed."
