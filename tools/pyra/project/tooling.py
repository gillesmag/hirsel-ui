"""Trusted tools, pinned SDK inputs and the interface to the Hirsel CLI."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile


CORE = ("ui_text", "ui_edit", "ui_core", "ui_widgets", "ui_host_darwin")
PACKAGES = CORE + ("ui_apple_darwin", "ui_login_darwin")
SHARE = Path(sys.argv[0]).resolve().parent
SDK_VERSION = 1
RECORD = ".pyra-generated.json"


class ProjectError(Exception):
    pass


def digest(path: Path) -> str:
    hasher = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(chunk)
    return hasher.hexdigest()


def file_hashes(directory: Path) -> dict:
    entries = {}
    for path in sorted(directory.rglob("*")):
        if path.is_symlink():
            raise ProjectError(f"Unexpected symlink in the installed template at {path}")
        if path.is_file():
            entries[str(path.relative_to(directory))] = digest(path)
    return entries


def atomic(path: Path, data: bytes, mode: int = 0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as handle:
        scratch = Path(handle.name)
        handle.write(data)
    try:
        scratch.chmod(mode)
        os.replace(scratch, path)
    finally:
        scratch.unlink(missing_ok=True)


@dataclass
class Installation:
    config: dict

    def tool(self, name):
        path, sha = self.config["pins"][name]
        if not Path(path).is_file() or digest(Path(path)) != sha:
            raise ProjectError(f"{name} changed. Run tools/pyra/install.sh again.")
        return path

    def sdk(self):
        path = SHARE / self.config["sdk"]
        if path.is_symlink() or file_hashes(path) != self.config["hashes"]:
            raise ProjectError("Installed UI framework snapshot changed. Run tools/pyra/install.sh again.")
        return path

    def engine(self, *args, quiet=False):
        grant = self.tool("policy") + " " + ",".join(self.config["profiles"])
        return execute([self.tool("engine"), "--hirsel-exec=" + grant, *args], quiet=quiet)

    def compiler(self, *args, quiet=False, cwd=None):
        return execute([self.tool("compiler"), *args], quiet=quiet, cwd=cwd)


def execute(argv, *, quiet=False, cwd=None, timeout=None):
    # No shell interpolation or project-provided environment overrides.
    cwd = Path(cwd or Path.cwd()).resolve()
    env = {"HOME": str(Path.home()), "PWD": str(cwd), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
           "HIRSEL_NO_RESIDENT": "1", "LANG": "en_US.UTF-8"}
    result = subprocess.run(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, capture_output=quiet, timeout=timeout)
    if result.returncode:
        reason = result.stderr.decode("utf8", "replace").strip().splitlines() if quiet else []
        detail = "\n".join(line for line in reason if not line.startswith("exec: "))
        raise ProjectError(detail or f"{Path(argv[0]).name} exited with status {result.returncode}")
    return result.stdout or b""


def relative(path: Path) -> str:
    try:
        return str(path.resolve().relative_to(Path.cwd()))
    except ValueError as exc:
        raise ProjectError("DIR must be below the current directory") from exc


def describe(installation: Installation, root: Path) -> dict:
    raw = installation.engine("describe", relative(root), quiet=True)
    app = plistlib.loads(raw)
    for field in ("info", "entitlements"):
        app[field] = plistlib.loads(app.pop(field + "_xml").encode())
    return app
