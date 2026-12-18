"""Exercise a real, hidden Hirsel preview using a disposable generated app."""
import os
from pathlib import Path
import re
import subprocess
import sys
import time


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


def await_output(proc, path, pattern, count=1):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        matches = re.findall(pattern, path.read_text())
        if len(matches) >= count:
            return matches[-1]
        if proc.poll() is not None:
            break
        time.sleep(0.1)
    raise RuntimeError(f"Expected {pattern!r} in preview log\n" + path.read_text()[-3000:])


def run(pyra, project):
    source = project / "app/app.hirsel"
    original = source.read_text()
    hidden = original.replace("opts.visible = !smoke", "opts.visible = false")
    assert hidden != original
    source.write_text(hidden)
    log = project / "preview.log"
    started = r"Started [^\n]+ \(pid ([0-9]+)\)"
    try:
        with log.open("w") as out:
            proc = subprocess.Popen([pyra, "run", "--watch"], cwd=project, stdout=out, stderr=out)
            try:
                first = int(await_output(proc, log, started))
                assert alive(first)
                source.write_text(hidden + "\nTHIS IS NOT HIRSEL\n")
                await_output(proc, log, "Waiting for an edit")
                assert alive(first), "A failed rebuild stopped the last usable preview"
                source.write_text(hidden.replace("Add one", "Add again"))
                second = int(await_output(proc, log, started, count=2))
                assert second != first and not alive(first) and alive(second)
            finally:
                proc.terminate()
                proc.wait(timeout=15)
            assert not alive(second), "A preview outlived its watcher"
            assert not list((project / "target/preview").glob(".running-*"))
    finally:
        source.write_text(original)
    print("Watch mode preserved a good preview, restarted after a successful edit and stopped its child.")


if __name__ == "__main__":
    run(sys.argv[1], Path(sys.argv[2]))
