"""Build the pinned project tool and starter SDK. Used only by install.sh."""
import hashlib
import io
import json
from pathlib import Path
import shlex
import shutil
import sys
import tempfile
import zipfile

# -I excludes the source directory. Use only its trusted sibling modules.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from plugins import DEVICES
from tooling import PACKAGES, ProjectError, RECORD, atomic, digest, file_hashes


TOOLS = {
    "codesign": "/usr/bin/codesign", "ditto": "/usr/bin/ditto", "xcrun": "/usr/bin/xcrun",
    "syspolicy_check": "/usr/bin/syspolicy_check", "python3": "/usr/bin/python3",
}


def setup(root: Path, share: Path, compiler: Path, names: str, features: str, photos: str):
    """Invoked by the installer, never by a project."""
    root, share, compiler = root.resolve(), share.resolve(), compiler.resolve()
    sources = root / "tools/pyra"
    with tempfile.TemporaryDirectory(dir=share) as temp:
        sdk = Path(temp) / "sdk"
        for package in PACKAGES:
            directory = root / package
            files = [directory / "hirsel.hcfg", *directory.glob("*.hirsel"),
                     *directory.glob("native/aarch64-apple-darwin/*.a")]
            for src in files:
                if src.is_symlink() or not src.is_file():
                    raise ProjectError(f"Invalid template input at {src}")
                dest = sdk / src.relative_to(root)
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, dest)
        shutil.copyfile(sources / "templates/app.hirsel.in", sdk / "app.hirsel.in")
        shutil.copyfile(root / "examples/atlas_darwin/PrivacyInfo.xcprivacy", sdk / "PrivacyInfo.xcprivacy")
        shutil.copyfile(root / "examples/desktop_darwin/PrivacyInfo.xcprivacy", sdk / "Preferences.xcprivacy")
        hashes = file_hashes(sdk)
        key = hashlib.sha256(json.dumps(hashes, sort_keys=True).encode()).hexdigest()[:20]
        installed = share / ("sdk-" + key)
        if not installed.exists():
            sdk.rename(installed)
        if installed.is_symlink() or file_hashes(installed) != hashes:
            raise ProjectError(f"Framework snapshot changed at {installed}")
    tools = {**TOOLS, "compiler": str(compiler), "engine": str(share / "pyra-bin"), "policy": str(share / "exec.hcfg")}
    pins = {k: [v, digest(Path(v))] for k, v in tools.items()}
    config = {
        "pins": pins, "profiles": names.split(","), "sdk": installed.name, "hashes": hashes,
        "features": list(DEVICES) if features == "all" else [s for s in features.split(",") if s],
        "photos": photos == "true",
    }
    script, record = share / "project.pyz", share / "project.json"
    # Only package trusted sources. The isolated launcher pins the whole
    # archive and does not search the app directory for Python modules.
    modules = ("__main__", "tooling", "plugins", "checks", "bundle", "preview", "distribute")
    payload = io.BytesIO()
    with zipfile.ZipFile(payload, mode="w") as archive:
        # Share the kit's archive verifier with doctor. The published pins
        # in a generated app can differ from a newer installed SDK.
        paths = {name: sources / "project" / (name + ".py") for name in modules}
        paths["archive_pins"] = root / "ui_host_darwin/native/pin-archives.py"
        for module, path in paths.items():
            if path.is_symlink() or not path.is_file():
                raise ProjectError(f"Invalid project tool source at {path}")
            data = path.read_bytes()
            compile(data, path.name, "exec")
            archive.writestr(zipfile.ZipInfo(module + ".py"), data)
    atomic(script, payload.getvalue())
    atomic(record, (json.dumps(config, sort_keys=True) + "\n").encode())
    quote = shlex.quote
    # Keep build and run on their existing narrow Exec policy. Project commands
    # have a separate, fixed allowlist and an isolated standard-library Python.
    launcher = f"""#!/bin/sh
set -eu
project=false
case "${{1:-}}" in
    create|sync|doctor|preview|distribute) project=true ;;
    build|run)
        dir=.
        command=true
        for arg in "$@"; do
            if "$command"; then command=false; continue; fi
            case "$arg" in --watch|--smoke) project=true ;; -*) ;; *) dir=$arg ;; esac
        done
        if [ -f "$dir/{RECORD}" ]; then project=true; fi
        ;;
esac
if "$project"; then
    check() {{
        sum=$(/usr/bin/shasum -a 256 "$1")
        if [ "${{sum%% *}}" != "$2" ]; then
            echo "pyra: installed project tool changed. Run tools/pyra/install.sh again." >&2
            exit 1
        fi
    }}
    check {quote(str(script))} {digest(script)}
    check {quote(str(record))} {digest(record)}
    check /usr/bin/python3 {pins['python3'][1]}
    exec /usr/bin/python3 -I -S {quote(str(script))} "$@"
fi
exec {quote(str(share / 'pyra-bin'))} {quote('--hirsel-exec=' + str(share / 'exec.hcfg') + ' ' + names)} "$@"
"""
    atomic(share.parent.parent / "bin/pyra", launcher.encode(), 0o755)


if __name__ == "__main__":
    try:
        root, share, compiler, names, features, photos = sys.argv[1:]
        setup(Path(root), Path(share), Path(compiler), names, features, photos)
    except (OSError, ValueError, ProjectError) as exc:
        sys.exit(f"pyra install: {exc}")
