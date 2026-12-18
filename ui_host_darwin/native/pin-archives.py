"""Verify the checked-in Darwin archives or publish one complete kit build."""

import hashlib
from pathlib import Path
import re
import sys


NATIVE = Path("native/aarch64-apple-darwin")
PIN = re.compile(
    r'(file:\s*"native/aarch64-apple-darwin/(libhirsel_darwin_(\w+)\.a)",\s*sha256:\s*")'
    r'([a-f0-9]{64})"'
)


def check(package, stage=None, *, quiet=False):
    config = package / "hirsel.hcfg"
    output = package / NATIVE
    source = stage or output
    pending = {}
    if any(p.is_symlink() for p in (package, config, package / "native", output, source)):
        raise SystemExit(f"{package}: symlinked native package or manifest")
    manifest = config.read_text()

    def pin(match):
        prefix, name, part, expected = match.groups()
        if name in pending:
            raise SystemExit(f"{config}: duplicate pin for {name}")
        archive = source / name
        if archive.is_symlink() or not archive.is_file():
            raise SystemExit(f"{archive}: missing or symlinked archive")
        data = archive.read_bytes()
        if not data.startswith(b"!<arch>\n") or len(data) == 8:
            raise SystemExit(f"{archive}: missing or empty archive")
        digest = hashlib.sha256(data).hexdigest()
        if stage is None and digest != expected:
            raise SystemExit(f"{archive}: expected {expected}, found {digest}")
        if not quiet:
            print(f"{part}_native sha256: {digest}")
        pending[name] = data
        return prefix + digest + '"'

    updated = PIN.sub(pin, manifest)
    extra = {p.name for p in source.glob("libhirsel_darwin_*.a")} - pending.keys()
    if not pending or extra:
        raise SystemExit(f"{config}: no pins or undeclared archives {sorted(extra)}")
    if stage is not None:
        # Validate the entire build before replacing any existing archive.
        for name, data in pending.items():
            path = output / name
            if not path.exists() or path.read_bytes() != data:
                path.write_bytes(data)
        if updated != manifest:
            config.write_text(updated)


if __name__ == "__main__":
    if len(sys.argv) == 1:
        root = Path(__file__).resolve().parents[2]
        for folder in ("ui_host_darwin", "ui_login_darwin", "ui_apple_darwin"):
            check(root / folder)
    elif len(sys.argv) == 4 and sys.argv[1] == "--publish":
        check(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        sys.exit("usage: pin-archives.py [--publish PACKAGE STAGE]")
