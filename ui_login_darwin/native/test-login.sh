#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
mkdir -p target
stage=$(mktemp -d "$root/target/login-test.XXXXXX")
trap 'rm -rf "$stage"' EXIT
compiler="${HIRSEL:-hirsel}"
"$compiler" inspect ui_host_darwin --foreign-header local/ui_host_darwin@0/win_native > "$stage/hdarw_abi.h"
"$compiler" inspect ui_login_darwin --foreign-header local/ui_login_darwin@0/login_native > "$stage/hdarl_abi.h"
xcrun clang -Wall -Werror -fblocks -I"$stage" ui_login_darwin/native/test-login.m \
    ui_login_darwin/native/aarch64-apple-darwin/libhirsel_darwin_login.a \
    ui_host_darwin/native/aarch64-apple-darwin/libhirsel_darwin_{win,gpu}.a \
    -framework AppKit -framework CoreVideo -framework Metal -framework AuthenticationServices \
    -o "$stage/login"
"$stage/login"
# Compile a real consumer too. The positive request targets a deliberately
# absent channel so the OS cannot open a browser during the test.
cp -R ui_core ui_edit ui_text ui_host_darwin ui_login_darwin "$stage/"
mkdir "$stage/client"
cat >"$stage/hirsel.hcfg" <<'HCFG'
pkg_v1.Workspace(
    members: ["ui_text", "ui_edit", "ui_core", "ui_host_darwin", "ui_login_darwin", "client"],
    charge: Some(ChargeV1),
)
HCFG
cat >"$stage/client/hirsel.hcfg" <<'HCFG'
pkg_v1.Package(
    name: "local/login_test", version: "0.1.0", min_hirsel: "0.5.2", charge: WorkspaceCharge,
    sources: [("main.hirsel", "main")],
    dependencies: [
        ("mac", Path(package: "local/ui_host_darwin", major: 0, path: "../ui_host_darwin", authority: [Foreign])),
        ("web", Path(package: "local/ui_login_darwin", major: 0, path: "../ui_login_darwin", authority: [Foreign, Random])),
    ],
    program: Some(Program(grants: Some([
        Foreign("local/ui_host_darwin@0/host/DarwinWin"),
        Foreign("local/ui_host_darwin@0/host/DarwinGpu"),
        Foreign("local/ui_login_darwin@0/login/DarwinWebAuthentication"),
        Random,
    ]))),
)
HCFG
cat >"$stage/client/main.hirsel" <<'HIRSEL'
pub fn main(
    windows: Foreign[mac.host.DarwinWin], gpu: Foreign[mac.host.DarwinGpu],
    web_auth: Foreign[web.login.DarwinWebAuthentication], r: Random,
) -> Result[(), ()] waits {
    let mut options = mac.host.window_options(400, 200)
    options.visible = false
    let Ok(take w) = mac.host.open_window_with_options(windows, gpu, "Login", options, []) else { return Error(()) }
    if !web.login.install(web_auth, w, 7) { return Error(()) }
    let mut req = web.login.Request(
        authorization_url: "http://provider.test/login", client_id: "demo",
        redirect_uri: "org.example.demo:/oauth", scopes: ["openid", "email"],
        ephemeral: true, expected_issuer: "",
    )
    let Error(InvalidRequest) = web.login.authorize(w, 8, 1, r, req) else { return Error(()) }
    req.authorization_url = "https://provider.test/login"
    let Error(Unavailable) = web.login.authorize(w, 8, 1, r, req) else { return Error(()) }
    Ok(())
}
HIRSEL
tools/pyra/macos-host build "$stage/client" -o "$stage/consumer"
if [ "${HIRSEL_TEST_NO_METAL:-0}" != 1 ]; then "$stage/consumer"; fi
