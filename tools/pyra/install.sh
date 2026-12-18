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
WITH_SWIFT=false
WITH_GOOGLE=false
WITH_PHOTOS=false
APPLE_SERVICES=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --with-swift-services) WITH_SWIFT=true ;;
        --with-google-sign-in) WITH_GOOGLE=true ;;
        --with-photo-library) WITH_PHOTOS=true ;;
        --with-apple-services=) echo "Expected at least one Apple service" >&2; exit 2 ;;
        --with-apple-services=*) APPLE_SERVICES="${1#*=}" ;;
        --with-device-services) APPLE_SERVICES=all ;;
        *) echo "usage: $0 [--with-swift-services] [--with-google-sign-in] [--with-photo-library] [--with-apple-services=feature,...|--with-device-services]" >&2; exit 2 ;;
    esac
    shift
done
if [ -n "$APPLE_SERVICES" ]; then
    # Fail before touching the installation on malformed input.
    # shellcheck source=ui_apple_darwin/host/features.sh
    . "$ROOT/ui_apple_darwin/host/features.sh"
    apple_features "$APPLE_SERVICES"
fi
if { "$WITH_PHOTOS" || [ -n "$APPLE_SERVICES" ]; } && ! "$WITH_GOOGLE"; then WITH_SWIFT=true; fi
HIRSEL="${HIRSEL:-$(command -v hirsel || echo "$HOME/.local/share/hirsel-cargo/hirsel")}"
real() { python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$1"; }
sha() { shasum -a 256 "$1" | awk '{print $1}'; }

HIRSEL_BIN="$(real "$(command -v "$HIRSEL")")"
CP="$(real /bin/cp)"
CODESIGN="$(real /usr/bin/codesign)"
OPEN="$(real /usr/bin/open)"
LSREGISTER="$(real /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister)"

PREFIX="$(real "$PREFIX")"
SHARE="$PREFIX/share/pyra"
POLICY="$SHARE/exec.hcfg"
NAMES="hirsel,cp,codesign,lsregister,open"
mkdir -p "$SHARE" "$PREFIX/bin"
STAGE="$(mktemp -d "$SHARE/.macos.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT

# Optional second Exec profile, using the same compiler executable with a
# separate link recipe. Never change the system or user toolchain. Publish
# only a completed profile, and reuse it across identical installs.
HOST_BIN=""
TOOLCHAIN="$(dirname "$HIRSEL_BIN")"
RECIPE="$TOOLCHAIN/link/aarch64-apple-darwin.json"
if [ -f "$RECIPE" ] && [ -f "$TOOLCHAIN/hirsel-core-toolchain.json" ]; then
    HOST_ID="$(shasum -a 256 "$ROOT/tools/pyra/macos-host" "$HIRSEL_BIN" "$RECIPE" \
                "$TOOLCHAIN/hirsel-core-toolchain.json" | shasum -a 256 | cut -c1-24)"
    HOST_DIR="$SHARE/macos-$HOST_ID"
    if [ ! -d "$HOST_DIR" ]; then
        if HIRSEL="$HIRSEL_BIN" "$ROOT/tools/pyra/macos-host" --prepare "$STAGE/profile" >/dev/null; then
            mv "$STAGE/profile" "$HOST_DIR"
        else
            echo "Native services unavailable with this toolchain. Installing standard pyra." >&2
        fi
    fi
    if [ -x "$HOST_DIR/hirsel" ] && cmp -s "$HIRSEL_BIN" "$HOST_DIR/hirsel"; then
        HOST_BIN="$HOST_DIR/hirsel"
        NAMES="$NAMES,hirsel-macos"
    fi
fi

# Swift services are trusted application host code and require Xcode.
# Keep both the install and each consuming app opt-in. The Exec grant
# binds the compiler, source directory and exact pre-signing digest.
SWIFT_SIGN=""
# Distribution builds enable the hardened runtime. Keep ordinary builds
# unchanged and restrict both timestamp forms in the signing profile.
ARCHIVE_SIGN=""
for timestamp in --timestamp --timestamp=none; do
    options="Lit(\"--options\"), Lit(\"runtime\"), Lit(\"$timestamp\")"
    ARCHIVE_SIGN+=", [Lit(\"--force\"), Lit(\"--sign\"), Any, $options, Any]"
    ARCHIVE_SIGN+=", [Lit(\"--force\"), Lit(\"--sign\"), Any, $options, Lit(\"--entitlements\"), Any, Any]"
done
install_swift_host() {
    local name="$1" script="$2" lib="libHirselAppleServices.dylib" digest
    if [ -z "$HOST_BIN" ]; then
        echo "Swift services require a packaged Apple Silicon Hirsel compiler." >&2
        exit 1
    fi
    echo "== Building the optional $name services host =="
    HIRSEL_APPLE_SERVICES="$APPLE_SERVICES" HIRSEL_PHOTO_LIBRARY="$WITH_PHOTOS" "$script" "$STAGE/$name"
    digest="$(sha "$STAGE/$name/$lib")"
    installed_host="$SHARE/$name-$HOST_ID-$digest"
    if [ ! -d "$installed_host" ]; then
        HIRSEL="$HIRSEL_BIN" "$ROOT/tools/pyra/macos-host" --prepare-swift "$STAGE/$name/profile" "$digest" >/dev/null
        mv "$STAGE/$name" "$installed_host"
    fi
    cmp -s "$HIRSEL_BIN" "$installed_host/profile/hirsel"
    test "$(sha "$installed_host/$lib")" = "$digest"
    NAMES="$NAMES,hirsel-$name,copy-$name"
    local signing="Lit(\"--identifier\"), Lit(\"dev.hirsel.$name.$digest\"), Any"
    SWIFT_SIGN+=", [Lit(\"--force\"), Lit(\"--sign\"), Any, $signing]"
    for timestamp in --timestamp --timestamp=none; do
        options="Lit(\"--options\"), Lit(\"runtime\"), Lit(\"$timestamp\")"
        SWIFT_SIGN+=", [Lit(\"--force\"), Lit(\"--sign\"), Any, $options, $signing]"
    done
}
if "$WITH_SWIFT"; then
    install_swift_host swift "$ROOT/ui_apple_darwin/host/build.sh"
    SWIFT_DIR="$installed_host"
fi
if "$WITH_GOOGLE"; then
    install_swift_host google "$ROOT/ui_apple_darwin/host/google/build.sh"
    GOOGLE_DIR="$installed_host"
    NAMES="$NAMES,copy-google-resources"
fi

# A child gets no environment but this. The compiler finds its caches under HOME and its
# linker on PATH; codesign finds a signing identity's keychain under HOME.
profile() { # name image argv0 forms [working directory]
    # Test installs use unique, short-lived prefixes. Respect the
    # compiler's opt-out so the resident does not outlive its profile.
    local compiler_env=""
    if [ "$3" = hirsel ] && [ "${HIRSEL_NO_RESIDENT:-}" = 1 ]; then
        compiler_env=', ("HIRSEL_NO_RESIDENT", Fixed("1"))'
    fi
    cat <<POLICY_EOF
    ("$1", Profile(
        image: "$2",
        sha256: "$(sha "$2")",
        argv0: "$3",
        args: $4,
        env: [("HOME", Fixed("$HOME")), ("PATH", Fixed("$(dirname "$HIRSEL_BIN"):/usr/bin:/bin:/usr/sbin:/sbin"))$compiler_env],
        dirs: [("root", "${5:-/}")],
    )),
POLICY_EOF
}
{
    echo "exec_v1.Policy(profiles: ["
    profile hirsel "$HIRSEL_BIN" hirsel '[[Lit("build"), Rest]]'
    if [ -n "$HOST_BIN" ]; then
        profile hirsel-macos "$HOST_BIN" hirsel '[[Lit("build"), Rest]]'
    fi
    if "$WITH_SWIFT"; then
        profile hirsel-swift "$SWIFT_DIR/profile/hirsel" hirsel '[[Lit("build"), Rest]]'
        profile copy-swift "$CP" cp '[[Lit("libHirselAppleServices.dylib"), Any]]' "$SWIFT_DIR"
    fi
    if "$WITH_GOOGLE"; then
        profile hirsel-google "$GOOGLE_DIR/profile/hirsel" hirsel '[[Lit("build"), Rest]]'
        profile copy-google "$CP" cp '[[Lit("libHirselAppleServices.dylib"), Any]]' "$GOOGLE_DIR"
        profile copy-google-resources "$CP" cp '[[Lit("-R"), Lit("Resources/."), Any]]' "$GOOGLE_DIR"
    fi
    profile cp "$CP" cp '[[Lit("-R"), Any, Any]]'
    profile codesign "$CODESIGN" codesign '[[Lit("--force"), Lit("--sign"), Any, Any], [Lit("--force"), Lit("--sign"), Any, Lit("--entitlements"), Any, Any]'"$ARCHIVE_SIGN$SWIFT_SIGN"']'
    profile lsregister "$LSREGISTER" lsregister '[[Lit("-f"), Any]]'
    profile open "$OPEN" open '[[Any]]'
    echo "])"
} > "$POLICY"

echo "== Building pyra =="
# `--dir .` is the directory pyra is started in: it reads the package and writes target/ there.
"$HIRSEL" build "$ROOT/tools/pyra" --release -o "$SHARE/pyra-bin" \
    --dir . --grant Stdout --grant Stderr --grant Tasks --grant Env=PWD \
    --grant "Exec=$POLICY $NAMES"

/usr/bin/python3 -I -B -S "$ROOT/tools/pyra/project/install.py" "$ROOT" "$SHARE" "$HIRSEL_BIN" \
    "$NAMES" "$APPLE_SERVICES" "$WITH_PHOTOS"

echo "Installed $PREFIX/bin/pyra"
case ":$PATH:" in
    *":$PREFIX/bin:"*) ;;
    *) echo "Add $PREFIX/bin to PATH to call it as \`pyra\`." ;;
esac
