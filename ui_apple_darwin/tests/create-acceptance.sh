#!/usr/bin/env bash
# Create a standalone app for operator-initiated checks. Does not launch it,
# choose a signing identity, request data, or invoke a payment operation.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
if [ "$#" -ne 4 ]; then
    echo "usage: $0 NAME BUNDLE_IDENTIFIER GOOGLE_CLIENT_ID STORE_PRODUCT_ID" >&2
    exit 2
fi
project="$1"
client="$3"
product="$4"
if [[ ! "$client" =~ ^([a-z0-9-]+)\.apps\.googleusercontent\.com$ || ${#client} -gt 255 ]]; then
    echo "Expected a Google client ID for a macOS application" >&2
    exit 2
fi
scheme="com.googleusercontent.apps.${client%%.*}"
if [[ ! "$product" =~ ^[a-zA-Z0-9._-]+$ || ${#product} -gt 255 ]]; then
    echo "Expected a StoreKit product identifier" >&2
    exit 2
fi
"${PYRA:-pyra}" create "$project" --platform macos --identifier "$2" --features auth,photos,store,keychain,google
sed "s/\"PRODUCT_ID\"/\"$product\"/" "$here/acceptance.hirsel" >"$project/app/app.hirsel"
cat >>"$project/pyra.toml" <<TOML
url_schemes = ["$scheme"]
# signing_identity = "Apple Development: ..."
# provisioning_profile = "Development.provisionprofile"

[macos.info]
GIDClientID = "$client"

[macos.entitlements]
# Supply concrete values authorized by the development profile before live checks.
# "com.apple.application-identifier" = "PREFIX.$2"
# "com.apple.developer.team-identifier" = "TEAMID"
# "keychain-access-groups" = ["PREFIX.$2"]
TOML
printf 'See docs/macos-verification.md for signed tests. To test startup only, use pyra run %s --smoke.\n' "$project"
