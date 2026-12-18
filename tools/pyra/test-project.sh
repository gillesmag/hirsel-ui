#!/usr/bin/env bash
# Exercise the installed commands in an isolated workspace. No access prompts,
# interactive windows, real signing identities, Launch Services or submissions.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
/usr/bin/python3 -I -B -S tools/pyra/tests/test_project.py
mkdir -p target
stage="$(mktemp -d "$root/target/project-test.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
export HIRSEL="${HIRSEL:-$(command -v hirsel)}"
export PREFIX="$stage/prefix"
export HIRSEL_NO_RESIDENT=1
"$root/tools/pyra/install.sh" --with-apple-services=audio,hotkeys
pyra="$PREFIX/bin/pyra"
mkdir -p "$stage/work space"
cd "$stage/work space"

reject() {
    local expected="$1"
    shift
    if "$@" >"$stage/rejection.txt" 2>&1; then
        echo "Command unexpectedly succeeded: $*" >&2
        exit 1
    fi
    grep -Fq -- "$expected" "$stage/rejection.txt" || { cat "$stage/rejection.txt" >&2; exit 1; }
}

"$pyra" doctor
reject "NAME" "$pyra" create ../escape
reject "Unknown or duplicate plugin" "$pyra" create bogus --features maps,maps
reject "Unknown or duplicate plugin" "$pyra" create bogus --features unknown
test ! -e bogus
"$pyra" create local_app --platform macos
reject "already exists" "$pyra" create local_app
cd local_app
"$pyra" doctor
test "$(grep -c 'Foreign("' app/hirsel.hcfg)" -eq 3
"$pyra" build --no-register
codesign --verify --strict "target/bundle/macos/Local App.app"
"$pyra" doctor --signed-app "target/bundle/macos/Local App.app"
lib="$(find vendor/ui_host_darwin/native -name 'libhirsel_darwin_maps.a' -print)"
cp "$lib" "$stage/map.a"
printf 'changed' >>"$lib"
reject 'expected' "$pyra" doctor
cp "$stage/map.a" "$lib"
cp PrivacyInfo.xcprivacy "$stage/privacy"
echo ' ' >>PrivacyInfo.xcprivacy
reject 'Signed resource' "$pyra" doctor --signed-app "target/bundle/macos/Local App.app"
cp "$stage/privacy" PrivacyInfo.xcprivacy
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then /usr/bin/python3 -I -S "$root/tools/pyra/tests/watch.py" "$pyra" "$PWD"; fi

cp app/app.hirsel "$stage/user.hirsel"
cp app/main.hirsel "$stage/entry.hirsel"
sed -i '' 's/^plugins = .*/plugins = ["maps", "viewer"]/' pyra.toml
reject 'pyra sync' "$pyra" doctor
reject 'pyra sync' "$pyra" build --no-register
echo 'broken syntax' >>app/app.hirsel
reject 'not accepted:' "$pyra" sync
cmp app/main.hirsel "$stage/entry.hirsel"
cp "$stage/user.hirsel" app/app.hirsel
"$pyra" sync
cmp app/app.hirsel "$stage/user.hirsel"
grep -q 'DarwinMaps' app/hirsel.hcfg
if grep -q 'DarwinLocation\|DarwinControls' app/hirsel.hcfg; then exit 1; fi
if grep -q 'NSLocation' pyra.toml; then exit 1; fi
"$pyra" doctor
cp app/plugins.hirsel "$stage/plugins.hirsel"
echo '// edited' >>app/plugins.hirsel
reject 'local edits' "$pyra" sync
cp "$stage/plugins.hirsel" app/plugins.hirsel
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$pyra" preview --smoke; fi
test ! -e 'target/preview/bundle/macos/.Local App.pyra'
"$pyra" distribute --ad-hoc
codesign -dvvvv "target/distribution/bundle/macos/Local App.app" 2>&1 | grep 'runtime'
cd ..

"$pyra" create sandboxed --sandbox
sed -i '' 's/^plugins = .*/plugins = ["maps", "viewer"]/' sandboxed/pyra.toml
cp sandboxed/pyra.toml "$stage/before-sync.toml"
"$pyra" sync sandboxed
"$pyra" doctor sandboxed > "$stage/guidance"
cmp sandboxed/pyra.toml "$stage/before-sync.toml"
grep -q 'com.apple.security.network.client' "$stage/guidance"
grep -q 'com.apple.security.files.user-selected.read-only' "$stage/guidance"
cat >>sandboxed/pyra.toml <<'PERMISSIONS'
"com.apple.security.network.client" = true
"com.apple.security.files.user-selected.read-only" = true
PERMISSIONS
"$pyra" build sandboxed --no-register
signed="target/bundle/macos/Sandboxed.app"
"$pyra" doctor sandboxed --signed-app "$signed" > "$stage/checked"
if grep -q 'If the app needs' "$stage/checked"; then exit 1; fi
codesign --force --sign - "$signed"
reject 'Signed entitlements' "$pyra" doctor sandboxed --signed-app "$signed"

"$pyra" create check_access --features camera --sandbox
reject NSCameraUsageDescription "$pyra" doctor check_access
grep -q -- '--with-apple-services=camera' "$stage/rejection.txt"
grep -q '"com.apple.security.device.camera" = true' check_access/pyra.toml
"$pyra" create capture --features microphone --sandbox --usage 'microphone=Record a voice note when you press Record.'
grep -q 'NSMicrophoneUsageDescription = "Record a voice note when you press Record."' capture/pyra.toml
grep -q '"com.apple.security.device.audio-input" = true' capture/pyra.toml
grep -q '"com.apple.security.device.microphone" = true' capture/pyra.toml

# The complete capability set must type-check. No service is invoked.
all="documents,folders,bookmarks,preferences,storage,system,resources,images,maps,viewer,webview,video,auth,login"
all+=",store,photos,keychain,google,camera,microphone,audio,screen,location,bluetooth,contacts,calendar,spotlight,icloud,hotkeys"
"$pyra" create everything --features "$all"
grep -q NSPrivacyAccessedAPICategoryUserDefaults everything/PrivacyInfo.xcprivacy
reject 'iCloud' "$pyra" doctor everything
"$pyra" create playback --features audio,hotkeys
"$pyra" doctor playback
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$pyra" run playback --smoke; fi
reject 'Developer ID' "$pyra" distribute playback
reject 'keychain-profile' "$pyra" distribute playback --notarize
reject 'keychain-profile' "$pyra" distribute playback --keychain-profile test
reject 'not allowed' "$pyra" distribute playback --ad-hoc --notarize --keychain-profile test
"$pyra" distribute playback --ad-hoc --dry-run
test ! -e target/distribution
"$pyra" distribute playback --ad-hoc
(
    cd target/distribution
    shasum -c Playback-local.zip.sha256
    ditto -x -k Playback-local.zip extracted
    app="extracted/Playback.app"
    codesign --verify --deep --strict "$app"
    codesign --verify --strict "$app/Contents/Frameworks/libHirselAppleServices.dylib"
    if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$app/Contents/MacOS/playback" --smoke; fi
)

# A changed template or tool is refused. build uses the same pinned Exec
# policy, including when a project command wraps it.
echo ' ' >>"$PREFIX"/share/pyra/sdk-*/app.hirsel.in
reject 'snapshot changed' "$pyra" create changed
test ! -e changed
echo ' ' >>"$PREFIX/share/pyra/project.pyz"
reject 'installed project tool changed' "$pyra" doctor
echo 'Pyra project and distribution tests passed.'
