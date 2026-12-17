# shellcheck shell=bash
# Sourced by the archive build and the isolated native test.
# Sets darwin_kit and creates a fresh stage directory for the caller.
HIRSEL_BIN="$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$(command -v "$HIRSEL")")"
darwin_kit="${HIRSEL_DARWIN_KIT:-$(dirname "$HIRSEL_BIN")/libexec/hirsel/darwin-foreign}"
# A cargo-built toolchain ships no kit; the standalone installation's kit carries the same pins.
if [ ! -x "$darwin_kit/darwin-cc" ] && [ -x "$HOME/.hirsel/current/libexec/hirsel/darwin-foreign/darwin-cc" ]; then
    darwin_kit="$HOME/.hirsel/current/libexec/hirsel/darwin-foreign"
fi
if [ ! -x "$darwin_kit/darwin-cc" ]; then
    echo "no Darwin foreign kit at $darwin_kit; set HIRSEL_DARWIN_KIT" >&2
    exit 1
fi
# The kit downloads its pinned compiler and headers here once and reuses them.
SCRATCH="${HIRSEL_DARWIN_SCRATCH:-$HOME/.cache/hirsel-darwin-kit}"
mkdir -p "$SCRATCH"
. "$darwin_kit/foreign-env.sh"
stage=""
darwin_setup "$SCRATCH"
: "${stage:?Darwin kit did not create its staging directory}"
trap 'rm -rf "$stage"' EXIT
