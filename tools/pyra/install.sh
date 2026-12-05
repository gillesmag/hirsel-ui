#!/usr/bin/env bash
set -euo pipefail

# Builds pyra and installs it as `pyra` in $PREFIX/bin (default ~/.local/bin).
#
# pyra starts other programs: the Hirsel compiler, cp, codesign, lsregister and open. A
# Hirsel program may only start what an Exec grant names, and the grant pins each program
# by its SHA-256. So this script writes that grant ($PREFIX/share/pyra/exec.hcfg) for the
# programs as they are on this machine, builds pyra against it, and installs a launcher
# that approves it. Run it again after the compiler or macOS is updated: pyra refuses to
# start a program whose bytes have changed.
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PREFIX="${PREFIX:-$HOME/.local}"
HIRSEL="${HIRSEL:-$HOME/.local/share/hirsel-cargo/hirsel}"
if [ ! -x "$HIRSEL" ]; then
    HIRSEL="$(command -v hirsel)"
fi
real() { python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$1"; }
sha() { shasum -a 256 "$1" | awk '{print $1}'; }

HIRSEL_BIN="$(real "$HIRSEL")"
CP="$(real /bin/cp)"
CODESIGN="$(real /usr/bin/codesign)"
OPEN="$(real /usr/bin/open)"
LSREGISTER="$(real /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister)"

SHARE="$PREFIX/share/pyra"
POLICY="$SHARE/exec.hcfg"
NAMES="hirsel,cp,codesign,lsregister,open"
mkdir -p "$SHARE" "$PREFIX/bin"

# A child gets no environment but this. The compiler finds its caches under HOME and its
# linker on PATH; codesign finds a signing identity's keychain under HOME.
profile() { # name image argv0 forms
    cat <<POLICY_EOF
    ("$1", Profile(
        image: "$2",
        sha256: "$(sha "$2")",
        argv0: "$3",
        args: $4,
        env: [("HOME", Fixed("$HOME")), ("PATH", Fixed("$(dirname "$HIRSEL_BIN"):/usr/bin:/bin:/usr/sbin:/sbin"))],
        dirs: [("root", "/")],
    )),
POLICY_EOF
}
{
    echo "exec_v1.Policy(profiles: ["
    profile hirsel "$HIRSEL_BIN" hirsel '[[Lit("build"), Rest]]'
    profile cp "$CP" cp '[[Lit("-R"), Any, Any]]'
    profile codesign "$CODESIGN" codesign '[[Lit("--force"), Lit("--sign"), Any, Any]]'
    profile lsregister "$LSREGISTER" lsregister '[[Lit("-f"), Any]]'
    profile open "$OPEN" open '[[Any]]'
    echo "])"
} > "$POLICY"

echo "== Building pyra =="
# `--dir .` is the directory pyra is started in: it reads the package and writes target/ there.
"$HIRSEL" build "$ROOT/tools/pyra" --release -o "$SHARE/pyra-bin" \
    --dir . --grant Stdout --grant Stderr --grant Tasks --grant Env=PWD \
    --grant "Exec=$POLICY $NAMES"

cat > "$PREFIX/bin/pyra" <<LAUNCHER_EOF
#!/bin/sh
# Written by tools/pyra/install.sh: approves pyra's Exec grant and starts it.
exec "$SHARE/pyra-bin" "--hirsel-exec=$POLICY $NAMES" "\$@"
LAUNCHER_EOF
chmod +x "$PREFIX/bin/pyra"

echo "Installed $PREFIX/bin/pyra"
case ":$PATH:" in
    *":$PREFIX/bin:"*) ;;
    *) echo "Add $PREFIX/bin to PATH to call it as \`pyra\`." ;;
esac
