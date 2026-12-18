"""Watch local inputs and own exactly one restartable child process."""
import os
from pathlib import Path
import plistlib
import signal
import subprocess
import sys
import tempfile
import time

from bundle import build_stage, stage_directory, verify_bundle
from checks import check_project
from tooling import ProjectError, RECORD, describe, execute


def watch_inputs(root: Path, app):
    # Include workspace UI sources so changes to a shared widget also refresh
    # a running example. Never watch the preview stage or build caches.
    workspace = next((p for p in (root, *root.parents) if (p / "hirsel.lock").is_file()), root)
    excluded = {".git", ".build", ".hirsel-cache", ".hirsel-core", "target", "node_modules"}
    paths = {}
    def include(p):
        try:
            s = p.lstat()
            paths[str(p)] = (s.st_ino, s.st_size, s.st_mtime_ns)
        except FileNotFoundError:
            pass
    for base, directories, names in os.walk(workspace):
        directories[:] = [d for d in directories if d not in excluded]
        for name in names:
            if name.endswith((".hirsel", ".hcfg", ".a")) or name in ("hirsel.lock", "pyra.toml", RECORD):
                include(Path(base) / name)
    for name in [*app.get("resources", []), app.get("icon"), app.get("provisioning_profile")]:
        if not name:
            continue
        p = root / name
        include(p)
        if p.is_dir() and not p.is_symlink():
            for child in p.rglob("*"):
                include(child)
    return paths


def stop_child(proc):
    if proc is not None and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def preview(inst, root, args):
    smoke = args.smoke
    watching = not (smoke or getattr(args, "once", False))
    app = {}
    child = None
    active = None
    def interrupt(*_):
        raise KeyboardInterrupt
    previous = signal.signal(signal.SIGTERM, interrupt)
    try:
        if watching:
            print("Watching for changes. A successful build restarts only this preview. Ctrl-C to stop.", flush=True)
        while True:
            candidate = None
            before = watch_inputs(root, app) if watching else None
            try:
                app = describe(inst, root)
                if watching:
                    before = watch_inputs(root, app)
                check_project(inst, root, app)
                source = build_stage(inst, root, app, "preview", release=args.release)
                # The existing process may still be reading bundle resources.
                # Run from an isolated copy so a bad edit cannot invalidate it.
                candidate = tempfile.TemporaryDirectory(prefix=".running-", dir=stage_directory("preview"))
                copy = Path(candidate.name) / source.name
                execute([inst.tool("ditto"), str(source), str(copy)])
                exe = verify_bundle(inst, app, copy, root=root)
                stop_child(child)
                if active:
                    active.cleanup()
                active, candidate = candidate, None
                command = [str(exe)] + (["--smoke"] if smoke else [])
                child = subprocess.Popen(command, cwd=root, stdin=subprocess.DEVNULL)
                if watching:
                    print(f"Started {app['name']} (pid {child.pid})", flush=True)
            except (ProjectError, OSError, ValueError, plistlib.InvalidFileException) as exc:
                if not watching:
                    raise
                print(f"pyra: {exc}\nWaiting for an edit.", file=sys.stderr)
            finally:
                if candidate:
                    candidate.cleanup()
            if not watching:
                status = child.wait(timeout=60 if smoke else None)
                if status:
                    raise ProjectError(f"Preview exited with status {status}")
                if smoke:
                    print("Preview smoke test passed.")
                return
            while child is None or child.poll() is None:
                time.sleep(0.35)
                if before != watch_inputs(root, app):
                    time.sleep(0.15)
                    print("Changes detected. Rebuilding…", flush=True)
                    break
            else:
                if child.returncode:
                    raise ProjectError(f"Preview exited with status {child.returncode}")
                return
    finally:
        signal.signal(signal.SIGTERM, previous)
        stop_child(child)
        if active:
            active.cleanup()
