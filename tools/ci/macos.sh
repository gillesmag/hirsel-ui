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

# Preserve the exit code and identify the failed check in the Actions summary.
# Only publish a source location or exception class, never arbitrary log text.
macos_check() {
    local name="$1" code=0 site
    shift
    if [ "${GITHUB_ACTIONS:-}" != true ]; then "$@"; return; fi
    echo "::group::$name"
    "$@" 2>&1 | tee "$stage/check.log" || code=$?
    echo "::endgroup::"
    if [ "$code" -ne 0 ]; then
        site="$(sed -En \
            -e 's/.*Assertion failed: .*, function ([[:alnum:]_]+), file ([[:alnum:]_.-]+), line ([0-9]+).*/\1 (\2:\3)/p' \
            -e 's#^(.*/)?([[:alnum:]_.-]+\.swift:[0-9]+:[0-9]+): error:.*#\2#p' \
            -e 's/^.*[/ ]([[:alnum:]_.-]+\.swift:[0-9]+): (Fatal error|Assertion failed|Precondition failed).*/\1/p' \
            -e "s/.*uncaught exception '([[:alnum:]_]+)'.*/\\1/p" \
            "$stage/check.log" | tail -1)"
        echo "::error title=$name::Exit $code${site:+ at $site}"
        return "$code"
    fi
}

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

macos_check "Locked dependencies" "$HIRSEL" fetch . --locked
macos_check "Darwin archives" tools/ci/verify-darwin.sh
macos_check "Workspace tests" "$HIRSEL" test --workspace . --frozen -j 2
macos_check "Native services" ui_host_darwin/native/test-services.sh
macos_check "Fonts and emoji" ui_host_darwin/native/test-text.sh
macos_check "Pointer build" ui_host_darwin/native/test-pointer.sh --build-only
macos_check "Trace build" ui_host_darwin/native/test-trace.sh --build-only
macos_check "Desktop host" ui_host_darwin/native/test-desktop.sh
macos_check "Desktop host with sanitizers" ui_host_darwin/native/test-desktop.sh --sanitize
macos_check "Browser authentication" ui_login_darwin/native/test-login.sh
macos_check "Pyra bindings" tools/pyra/test-bindings.sh
macos_check "Pyra bundles" tools/pyra/test-macos.sh
macos_check "Pyra projects" tools/pyra/test-project.sh
macos_check "Swift services" ui_apple_darwin/tests/test-services.sh
flags=(--with-device-services --with-photo-library)
if "$google"; then flags+=(--with-google-sign-in); fi
macos_check "Optional Apple services" ui_apple_darwin/tests/test-services.sh "${flags[@]}"

# The same app scenes run everywhere. A GPU-equipped host also runs the
# CPU vs Metal per-pixel comparisons, including an independent golden scene.
screenshots="${HIRSEL_VISUAL_RESULTS:-$stage/out}"
mkdir -p "$stage/out" "$screenshots"
screenshots="$(cd "$screenshots" && pwd -P)"
macos_check "Build visual fixtures" "$HIRSEL" build --release examples/gpu_diff_darwin -o "$stage/render"
macos_check "Build image comparator" xcrun swiftc -O -swift-version 6 -warnings-as-errors tools/ci/compare-notes.swift -o "$stage/compare-notes"
cd "$stage"
save_results() {
    if [ "$stage/out" != "$screenshots" ]; then
        cp -R "$stage/out/." "$screenshots/"
    fi
    rm -rf "$stage"
}
trap save_results EXIT
if [ "$HIRSEL_TEST_NO_METAL" = 0 ]; then
    macos_check "Metal renderer" ./render
    macos_check "Notes Metal comparison" ./render --notes
    cat out/*_status.txt
else
    macos_check "Notes CPU renderer" ./render --notes-cpu
fi
macos_check "Notes reference images" ./compare-notes "$root/tools/ci/goldens" out
echo "macOS checks passed."
