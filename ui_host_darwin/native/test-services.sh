#!/usr/bin/env bash
# The smoke app uses a fresh bundle identifier, disposable defaults, an
# in-bundle asset and two links that it must refuse to follow.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd -P)"
cd "$root"
mkdir -p target
stage=$(mktemp -d "$root/target/native-test.XXXXXX")
identifier="local.hirsel.native-fixture-$(uuidgen)"
support="$HOME/Library/Application Support/$identifier"
cache="$HOME/Library/Caches/$identifier"
test ! -e "$support" && test ! -e "$cache" || exit 1
cleanup() {
    /usr/bin/defaults delete "$identifier" 2>/dev/null || true
    rm -rf "$stage" "$support" "$cache"
}
trap cleanup EXIT
contents="$stage/Fixture.app/Contents"
mkdir -p "$contents/MacOS" "$contents/Resources/assets"
hirsel_bin="$(tools/pyra/macos-host --prepare "$stage/host")"
# This profile only exists for the two fixture builds below.
export HIRSEL_NO_RESIDENT=1
"$hirsel_bin" build examples/native_darwin -o "$stage/native"
for framework in WebKit AVKit LocalAuthentication; do
    otool -L "$stage/native" | grep -q "/$framework.framework/"
done
"$stage/native" --smoke
cp "$stage/native" "$contents/MacOS/native"
cp examples/native_darwin/{guide.html,PrivacyInfo.xcprivacy} "$contents/Resources/"
printf 'hello' >"$contents/Resources/assets/test.txt"
mkdir "$contents/Resources/assets/"{1.5x,2.0x,4x}
printf 'fraction' >"$contents/Resources/assets/1.5x/test.txt"
printf 'retina' >"$contents/Resources/assets/2.0x/test.txt"
printf 'native' >"$contents/Resources/assets/test@2x.txt"
printf 'larger' >"$contents/Resources/assets/4x/test.txt"
printf 'only' >"$contents/Resources/assets/2.0x/only.txt"
printf 'root' >"$contents/Resources/logo@2x"
ln -s 4x "$contents/Resources/assets/3x"
ln -s test.txt "$contents/Resources/assets/2.0x/link"
ln -s test.txt "$contents/Resources/assets/link"
ln -s assets "$contents/Resources/other"
cat >"$contents/Info.plist" <<PLIST
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>native</string>
<key>CFBundleIdentifier</key><string>$identifier</string>
<key>CFBundleName</key><string>Native Fixture</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.2.3</string>
<key>CFBundleVersion</key><string>7</string>
<key>LSUIElement</key><true/>
</dict></plist>
PLIST
/usr/bin/defaults write "$identifier" unrelated -string untouched
"$contents/MacOS/native" --smoke --fixture

# Test an independent executable with no window dependency. A standalone
# workspace also catches references to archives that happen to be linked
# by the full demo. No synthetic bookmark bytes are accepted by the app.
mkdir "$stage/probe"
cp -R ui_core ui_edit ui_text ui_host_darwin "$stage/"
cp ui_host_darwin/native/standalone_test.hirsel "$stage/probe/main.hirsel"
cat >"$stage/hirsel.hcfg" <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "probe"],
    charge: Some(ChargeV1),
)
HCFG
cat >"$stage/probe/hirsel.hcfg" <<'HCFG'
pkg_v1.Package(
    name: "local/probe", version: "0.1.0", min_hirsel: "0.5.2", charge: WorkspaceCharge,
    sources: [("main.hirsel", "main"), ("fixture.hirsel", "fixture")],
    foreign: Some([
        ("fixture", Native(symbols: "probe_", thread: Some(Any), archives: [
            ArchiveFile(target: "aarch64-apple-darwin", file: "libprobe.a",
                sha256: "0000000000000000000000000000000000000000000000000000000000000000",
                system: Some(["Foundation", "objc"])),
        ])),
    ]),
    dependencies: [
        ("mac", Path(package: "local/ui_host_darwin", major: 0, path: "../ui_host_darwin", authority: [Foreign])),
    ],
    program: Some(Program(grants: Some([
        Foreign("local/probe@0/main/TestFixture"),
        Foreign("local/ui_host_darwin@0/auth/DarwinAuthentication"),
        Foreign("local/ui_host_darwin@0/preferences/DarwinPreferences"),
        Foreign("local/ui_host_darwin@0/storage/DarwinStorage"),
        Foreign("local/ui_host_darwin@0/document/DarwinBookmarks"),
        Foreign("local/ui_host_darwin@0/document/DarwinDocuments"),
        Foreign("local/ui_host_darwin@0/document/DarwinFolders"),
    ]))),
)
HCFG
echo 'pub fn seed(cap: Foreign[main.TestFixture]) -> u32 waits' >"$stage/probe/fixture.hirsel"
printf '!<arch>\n' >"$stage/probe/libprobe.a"
(
    cd "$stage"
    HIRSEL="${HIRSEL:-hirsel}"
    # shellcheck source=ui_host_darwin/native/setup-kit.sh
    . "$root/ui_host_darwin/native/setup-kit.sh"
    : "${stage:?}" "${darwin_kit:?}"
    "$HIRSEL" inspect probe --foreign-header local/probe@0/fixture >"$stage/probe_abi.h"
    "$darwin_kit/darwin-cc" -std=c11 -O2 -fPIC -I"$stage" -I"$root/ui_host_darwin/native" \
        -c "$root/ui_host_darwin/native/standalone_fixture.c" -o "$stage/fixture.o"
    "$darwin_kit/foreign-archive.sh" --native "$stage/libprobe.a" "$stage/fixture.o"
    cp "$stage/libprobe.a" probe/libprobe.a
    digest=$(shasum -a 256 probe/libprobe.a | cut -d' ' -f1)
    sed -E -i '' "s/0{64}/$digest/" probe/hirsel.hcfg
    "$hirsel_bin" build probe -o standalone
)
"$stage/standalone" --raw
cp "$stage/standalone" "$contents/MacOS/native"
"$contents/MacOS/native" --seed
test "$(stat -f %Lp "$support/Hirsel/entry")" = 600
printf 'original' > "$support/other"
ln -s ../other "$support/Hirsel/link"
ln "$support/other" "$support/Hirsel/hard"
mkdir "$support/Hirsel/folder"
"$contents/MacOS/native"
test "$(cat "$support/other")" = original
rmdir "$cache/Hirsel"
ln -s "$support" "$cache/Hirsel"
"$contents/MacOS/native" --redirected
test ! -e "$support/entry"
test "$(/usr/bin/defaults read "$identifier" unrelated)" = untouched
test "$(cat "$contents/Resources/assets/test.txt")" = hello
echo "Darwin service smoke tests passed."
