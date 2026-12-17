#!/usr/bin/env bash
# Build the generated files as a real plugin in a disposable workspace.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
mkdir -p target
work="$(mktemp -d "$root/target/bindings.XXXXXX")"
trap 'rm -rf "$work"' EXIT
HIRSEL="${HIRSEL:-hirsel}"
generator="$root/tools/pyra/macos-bindings"
"$generator" --check ui_login_darwin/login_bridge.json
cp -R ui_core ui_edit ui_text ui_host_darwin "$work/"
cp -R tools/pyra/tests/bindings "$work/probe"
cd "$work"
cat >hirsel.hcfg <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "probe"],
    charge: Some(ChargeV1),
)
HCFG
cat >probe/hirsel.hcfg <<'HCFG'
pkg_v1.Package(
    name: "local/probe", version: "0.1.0", min_hirsel: "0.5.2", charge: WorkspaceCharge,
    sources: [("main.hirsel", "main"), ("probe_api.hirsel", "probe_api"), ("fixture.hirsel", "fixture")],
    foreign: Some([
        ("fixture", Native(symbols: "probe_", thread: Some(Any), archives: [
            ArchiveFile(target: "aarch64-apple-darwin", file: "libprobe.a",
                sha256: "0000000000000000000000000000000000000000000000000000000000000000",
                system: Some(["objc"])),
        ])),
    ]),
    dependencies: [
        ("mac", Path(package: "local/ui_host_darwin", major: 0, path: "../ui_host_darwin", authority: [Foreign])),
        ("ui_core", Path(package: "local/ui_core", major: 0, path: "../ui_core", authority: [])),
    ],
    program: Some(Program(grants: Some([
        Foreign("local/probe@0/main/Probe"),
        Foreign("local/ui_host_darwin@0/host/DarwinWin"),
        Foreign("local/ui_host_darwin@0/host/DarwinGpu"),
    ]))),
)
HCFG
echo 'pub fn register(cap: Foreign[main.Probe]) -> u32' >probe/fixture.hirsel
printf '!<arch>\n' >probe/libprobe.a
reject_binding() {
    if "$generator" "$@" >invalid.log 2>&1; then
        echo "Expected binding failure for $*" >&2
        exit 1
    fi
}
sed 's/"id": 4/"id": 13/' probe/probe_api.json >probe/duplicate.json
reject_binding probe/duplicate.json
grep -q 'unique positive' invalid.log
sed 's/"title", "String"/"title", "Invalid"/' probe/probe_api.json >probe/bad.json
reject_binding probe/bad.json
grep -q 'unknown type' invalid.log
cp probe/probe_api.json probe/main.json
reject_binding probe/main.json
grep -q 'handwritten' invalid.log
"$generator" probe/probe_api.json
echo '// stale' >>probe/native/probe_api.h
reject_binding --check probe/probe_api.json
grep -q 'out of date' invalid.log
"$generator" probe/probe_api.json
"$generator" --check probe/probe_api.json
(
    # shellcheck source=ui_host_darwin/native/setup-kit.sh
    . "$root/ui_host_darwin/native/setup-kit.sh"
    : "${stage:?}" "${darwin_kit:?}"
    "$HIRSEL" inspect probe --foreign-header local/probe@0/fixture >"$stage/probe_abi.h"
    "$darwin_kit/darwin-cc" -std=c11 -O2 -Wall -Wextra -Werror -Wno-unterminated-string-initialization \
        -fPIC -I"$stage" -I"$work/ui_host_darwin/native" -I"$work/probe/native" \
        -c probe/probe.c -o "$stage/probe.o"
    "$darwin_kit/foreign-archive.sh" --native "$stage/libprobe.a" "$stage/probe.o"
    cp "$stage/libprobe.a" probe/libprobe.a
    digest=$(shasum -a 256 probe/libprobe.a | cut -d' ' -f1)
    sed -E -i '' "s/0{64}/$digest/" probe/hirsel.hcfg
)
"$HIRSEL" build probe -o generated
./generated
echo "Generated plugin tests passed."
