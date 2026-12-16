#!/usr/bin/env bash
# Build within dedicated, pinned workspaces to inherit their lockfiles.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
root=$(cd "$1" && pwd)
out="$root/references"
mkdir -p "$out"
export CARGO_PROFILE_DEV_DEBUG=0 CARGO_PROFILE_DEV_INCREMENTAL=false CARGO_NET_GIT_FETCH_WITH_CLI=true
export RUSTUP_HOME="${STUDIO_RUSTUP_HOME:-$root/rustup}"
checkout() {
    local project=$1 repo=$2 rev=$3 bin=$4
    local work="$root/$project"
    if [[ ! -e "$work" ]]; then
        git init -q "$work"
        git -C "$work" fetch -q --depth=1 "https://github.com/$repo.git" "$rev"
        git -C "$work" checkout -q --detach FETCH_HEAD
    fi
    if [[ $(git -C "$work" rev-parse HEAD) != "$rev" ]]; then
        echo "Expected $project $rev in $work" >&2
        exit 1
    fi
    mkdir -p "$work/$bin"
    cp "$here/$project.rs" "$work/$bin/hirsel_reference.rs"
    cp "$here/model.rs" "$work/$bin/model.inc"
    echo "$rev" > "$out/$project.revision"
}
checkout rune anomalyco/rune da36cba86360ac29c144182a04688835c5a2ce30 examples/hello/src/bin
checkout gpui zed-industries/gpui c1454b4b48fd7e2ba79cdbd86094ddddc1862e72 crates/gpui_visual_tests/src/bin
# Only install the compiler into the disposable cache, never change the user's default.
export RUSTUP_TOOLCHAIN=1.100.0
if ! rustup run "$RUSTUP_TOOLCHAIN" rustc --version >/dev/null 2>&1; then
    rustup toolchain install "$RUSTUP_TOOLCHAIN" --profile minimal --no-self-update
fi
bash "$root/gpui/crates/gpui_visual_tests/fonts/fetch-cjk-font.sh"
(cd "$root/gpui" && cargo run --locked -p gpui_visual_tests --features test-support --bin hirsel_reference -- "$out")
(cd "$root/rune" && cargo run --locked -p hello --bin hirsel_reference -- "$out")
