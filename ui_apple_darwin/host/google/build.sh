#!/usr/bin/env bash
# Explicitly requested Google SDK application host. Resolve only the
# revisions in Package.resolved and package the SDK privacy resources.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
if [ "$#" != 1 ]; then echo "usage: $0 output-directory" >&2; exit 2; fi
mkdir -p "$1"
out="$(cd "$1" && pwd)"
work="$(mktemp -d "$out/.sdk.XXXXXX")"
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir -p Sources/GoogleHost
cp "$here/Package.swift" "$here/Package.resolved" .
cp "$here/Google.swift" "$here/../"*.swift Sources/GoogleHost/
options=(-c release --product HirselAppleServices --force-resolved-versions)
# shellcheck source=ui_apple_darwin/host/features.sh
. "$here/../features.sh"
apple_features "${HIRSEL_APPLE_SERVICES:-}"
if [ "${#APPLE_FLAGS[@]}" -gt 0 ]; then
    for option in "${APPLE_FLAGS[@]}"; do options+=(-Xswiftc "$option"); done
fi
xcrun swift build "${options[@]}"
cmp Package.resolved "$here/Package.resolved"
lib="$out/libHirselAppleServices.dylib"
cp .build/release/libHirselAppleServices.dylib "$lib"
xcrun install_name_tool -id '@executable_path/../Frameworks/libHirselAppleServices.dylib' "$lib"
# The consumer will replace this ad-hoc signature with its own.
codesign --force --sign - "$lib"
otool -l "$lib" >"$out/host-commands.txt"
otool -L "$lib" >"$out/host-libraries.txt"
if tail -n +3 "$out/host-libraries.txt" | grep -Ev '^[[:space:]]+(/System/Library/|/usr/lib/)' ; then
    echo "Unexpected library in Google Sign-In host." >&2
    exit 1
fi
# The SDK's transport dependency installs two background transfer
# observers at application launch. Flag new or different startup code
# for review when updating the package lock or the build toolchain.
nm "$lib" | sed -n 's/^.* \(+\[.* load\]\)$/\1/p' | LC_ALL=C sort >"$out/launch.txt"
expected="$(printf '%s\n' '+[GTMSessionFetcher load]' '+[GTMSessionUploadFetcher load]')"
if [ "$(cat "$out/launch.txt")" != "$expected" ] ||
   grep -Eq 'sectname (__mod_init_func|__objc_nlcatlist|__init_offsets)' "$out/host-commands.txt"; then
    echo "Review the SDK launch hooks before updating Google Sign-In." >&2
    exit 1
fi
mkdir -p "$out/Resources/HirselLicenses"
cp -R .build/release/*.bundle "$out/Resources/"
# SwiftPM 6.3 emits flat resource bundles. SwiftPM 6.4 uses the macOS
# Contents layout. Preserve the package's layout and validate its manifest.
resources="$out/Resources/GoogleSignIn_GoogleSignIn.bundle"
if [ -d "$resources/Contents" ]; then resources="$resources/Contents/Resources"; fi
plutil -lint "$resources/PrivacyInfo.xcprivacy"
for package in .build/checkouts/*; do
    cp "$package/LICENSE" "$out/Resources/HirselLicenses/$(basename "$package").txt"
done
cp Package.resolved "$out/Resources/HirselLicenses/SwiftPackages.json"
