"""Build a private bundle through Pyra and verify the resulting signature."""
import os
from pathlib import Path
import plistlib
import re
import subprocess

from tooling import ProjectError, digest, execute, file_hashes, relative


def stage_directory(stage):
    target = Path.cwd() / "target" / stage
    for p in (target.parent, target, target / "bundle", target / "bundle/macos"):
        if p.is_symlink() or p.exists() and not p.is_dir():
            raise ProjectError(f"Expected a local build directory at {p}")
    return target


def check_signature(codesign, path, app, distribution):
    args = [codesign, "--verify", "--strict", "--deep"]
    local = app["signing_identity"] == "-"
    if distribution and not local:
        args.append("-R=anchor apple generic")
    execute([*args, str(path)], quiet=True)
    # codesign puts its human-readable signature details on stderr.
    details = subprocess.run([codesign, "--display", "--verbose=4", str(path)], capture_output=True,
                             stdin=subprocess.DEVNULL, env={"PATH": "/usr/bin:/bin", "LANG": "C"})
    signature = details.stderr
    if details.returncode or (b"Signature=adhoc" in signature) != local:
        raise ProjectError(f"Signature type does not match signing_identity for {path.name}")
    if distribution:
        hardened = re.search(rb"flags=0x[0-9a-f]+\([^)]*\bruntime\b", signature)
        if app["hardened_archive"] and not hardened:
            raise ProjectError(f"Release signature lacks the hardened runtime for {path.name}")
        if not local and (b"Authority=Developer ID Application:" not in signature or b"Timestamp=" not in signature):
            raise ProjectError("Expected a time-stamped Developer ID Application signature")
    team = re.search(rb"(?m)^TeamIdentifier=(.+)$", signature)
    return team[1] if team else None


def verify_bundle(inst, app, path, *, root, distribution=False):
    if path.is_symlink() or not path.is_dir() or any(p.is_symlink() for p in path.rglob("*")):
        raise ProjectError(f"Missing app or symlink in {path}")
    contents = path / "Contents"
    executable = contents / "MacOS" / app["binary"]
    if not executable.is_file() or not os.access(executable, os.X_OK):
        raise ProjectError(f"Missing executable at {executable}")
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    if info != app["info"]:
        raise ProjectError("Bundle metadata differs from pyra.toml. Rebuild the app.")
    codesign = inst.tool("codesign")
    team = check_signature(codesign, path, app, distribution)
    raw = execute([codesign, "--display", "--entitlements", "-", "--xml", str(path)], quiet=True)
    signed = plistlib.loads(raw) if raw else {}
    if plistlib.dumps(signed) != plistlib.dumps(app["entitlements"]):
        raise ProjectError("Signed entitlements differ from pyra.toml. Rebuild the app.")
    if app["swift_services"]:
        lib = contents / "Frameworks/libHirselAppleServices.dylib"
        if check_signature(codesign, lib, app, distribution) != team:
            raise ProjectError("Embedded Swift host and application have different signing teams")
    profile = contents / "embedded.provisionprofile"
    expected = app["provisioning_profile"]
    if profile.exists() != bool(expected) or expected and digest(profile) != digest(root / expected):
        raise ProjectError("Embedded provisioning profile differs from pyra.toml")
    for name in [app["icon"], *app["resources"]]:
        if not name:
            continue
        source = root / name
        resource = contents / "Resources" / source.name
        if source.is_dir():
            matches = resource.is_dir() and file_hashes(resource) == file_hashes(source)
        else:
            matches = resource.is_file() and digest(resource) == digest(source)
        if not matches:
            raise ProjectError(f"Signed resource differs from project input {name}")
    return executable


def build_stage(inst, root, app, stage, *, release=False):
    output = stage_directory(stage)
    flag = "--preview" if stage == "preview" else "--archive"
    cmd = ["build", relative(root), flag]
    if release:
        cmd.append("--release")
    inst.engine(*cmd)
    return output / "bundle/macos" / (app["name"] + ".app")
