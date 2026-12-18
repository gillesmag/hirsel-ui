#!/usr/bin/env bash
# Rebuild with the pinned foreign kit in a private workspace so this test
# cannot silently repin an archive in the caller's checkout.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd -P)"
cd "$root"
python3 ui_host_darwin/native/pin-archives.py
mkdir -p target
stage="$(mktemp -d "$root/target/rebuild.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
cp -R ui_text ui_edit ui_core ui_host_darwin ui_login_darwin ui_apple_darwin shaders "$stage/"
mkdir -p "$stage/tools/pyra"
cp tools/pyra/macos-bindings "$stage/tools/pyra/"
cat >"$stage/hirsel.hcfg" <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "ui_login_darwin", "ui_apple_darwin"],
    charge: Some(ChargeV1),
)
HCFG
cd "$stage"
for package in ui_host_darwin ui_login_darwin ui_apple_darwin; do
    "./$package/native/build.sh"
    for file in "$package"/native/aarch64-apple-darwin/*.a "$package/hirsel.hcfg"; do
        if ! cmp "$root/$file" "$file"; then
            echo "Stale Darwin build. Rebuild $package with its native/build.sh and commit the new pins." >&2
            exit 1
        fi
    done
done
echo "Darwin archives match their native sources."
