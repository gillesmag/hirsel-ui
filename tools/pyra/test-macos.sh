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
cp -R ui_core ui_edit ui_text ui_host_darwin "$stage/work/"
cp -R examples/native_darwin "$stage/work/examples/"
cd "$stage/work"
cat >hirsel.hcfg <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "examples/native_darwin"],
    charge: Some(ChargeV1),
)
HCFG
app="target/bundle/macos/Hirsel Preview.app"
exe="$app/Contents/MacOS/native_darwin"
"$PREFIX/bin/pyra" build examples/native_darwin --no-register
codesign --verify --strict "$app"
plutil -lint "$app/Contents/Info.plist" "$app/Contents/Resources/PrivacyInfo.xcprivacy"
cmp examples/native_darwin/guide.html "$app/Contents/Resources/guide.html"
test ! -e "$app/Contents/embedded.provisionprofile"
otool -L "$exe" >full.txt
for fw in WebKit AVKit AuthenticationServices PDFKit UserNotifications; do
    grep -q "/$fw.framework/" full.txt
done
"$exe" --smoke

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
echo "Pyra bundle tests passed."
