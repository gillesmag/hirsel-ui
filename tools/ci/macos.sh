#!/usr/bin/env bash
# The same checks run locally and on hosted Apple Silicon. No production
# credentials, service accounts, prompts or user-visible windows.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd -P)"
cd "$root"
mode=auto
google=false
for arg in "$@"; do
    case "$arg" in
        --require-metal) mode=required ;;
        --without-metal) mode=off ;;
        --with-google) google=true ;;
        *) echo "usage: $0 [--require-metal | --without-metal] [--with-google]" >&2; exit 2 ;;
    esac
done
export HIRSEL="${HIRSEL:-$(command -v hirsel)}"
export HIRSEL_NO_RESIDENT=1
mkdir -p target
stage="$(mktemp -d "$root/target/macos-ci.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
"$HIRSEL" --version
xcrun swiftc --version
xcodebuild -version
echo 'import Metal
print(MTLCreateSystemDefaultDevice() == nil ? "unavailable" : "available")' >"$stage/probe.swift"
device="$(xcrun swift "$stage/probe.swift")"
if [ "$mode" = required ] && [ "$device" != available ]; then
    echo "A Metal device is required for this run." >&2
    exit 1
fi
export HIRSEL_TEST_NO_METAL=0
if [ "$mode" = off ] || [ "$device" != available ]; then
    echo '::notice::Running without Metal. Checking CPU goldens, host APIs and signed bundles. GPU and app launch checks require a Metal Mac.'
    export HIRSEL_TEST_NO_METAL=1
fi

"$HIRSEL" fetch . --locked
tools/ci/verify-darwin.sh
"$HIRSEL" test --workspace . --frozen -j 2
ui_host_darwin/native/test-services.sh
ui_host_darwin/native/test-text.sh
ui_host_darwin/native/test-pointer.sh --build-only
ui_host_darwin/native/test-trace.sh --build-only
ui_host_darwin/native/test-desktop.sh
ui_host_darwin/native/test-desktop.sh --sanitize
ui_login_darwin/native/test-login.sh
tools/pyra/test-bindings.sh
tools/pyra/test-macos.sh
tools/pyra/test-project.sh
ui_apple_darwin/tests/test-services.sh
flags=(--with-device-services --with-photo-library)
if "$google"; then flags+=(--with-google-sign-in); fi
ui_apple_darwin/tests/test-services.sh "${flags[@]}"

# The same app scenes run everywhere. A GPU-equipped host also runs the
# CPU vs Metal per-pixel comparisons, including an independent golden scene.
screenshots="${HIRSEL_VISUAL_RESULTS:-$stage/out}"
mkdir -p "$stage/out" "$screenshots"
screenshots="$(cd "$screenshots" && pwd -P)"
"$HIRSEL" build --release examples/gpu_diff_darwin -o "$stage/render"
xcrun swiftc -O -swift-version 6 -warnings-as-errors tools/ci/compare-notes.swift -o "$stage/compare-notes"
cd "$stage"
save_results() {
    if [ "$stage/out" != "$screenshots" ]; then
        cp -R "$stage/out/." "$screenshots/"
    fi
    rm -rf "$stage"
}
trap save_results EXIT
if [ "$HIRSEL_TEST_NO_METAL" = 0 ]; then
    ./render
    ./render --notes
    cat out/*_status.txt
else
    ./render --notes-cpu
fi
./compare-notes "$root/tools/ci/goldens" out
echo "macOS checks passed."
