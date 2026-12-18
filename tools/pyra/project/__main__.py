"""Installed project commands. Pyra owns manifest parsing and bundle assembly."""
import argparse
import json
from pathlib import Path
import plistlib
import subprocess
import sys

from checks import check_project, doctor
from distribute import distribute
from plugins import FEATURES, create, sync
from preview import preview
from tooling import Installation, ProjectError, RECORD, SHARE, describe, relative


def parser():
    cli = argparse.ArgumentParser(prog="pyra", allow_abbrev=False)
    options = cli.add_subparsers(dest="command", required=True)
    create_cmd = options.add_parser("create", allow_abbrev=False)
    create_cmd.add_argument("name")
    create_cmd.add_argument("--platform", choices=("macos",), default="macos")
    create_cmd.add_argument("--identifier")
    create_cmd.add_argument("--sandbox", action="store_true", help="configure App Sandbox")
    create_cmd.add_argument("--features", "--plugins", default="", help="comma-separated list from " + ", ".join(FEATURES))
    create_cmd.add_argument("--usage", default=[], action="append", metavar="FEATURE=REASON",
                            help="provide a usage description in the app's own words")
    for command in ("sync", "doctor", "preview", "run", "distribute"):
        sub = options.add_parser(command, allow_abbrev=False)
        sub.add_argument("dir", nargs="?", default=".")
        if command == "doctor":
            sub.add_argument("--signed-app", metavar="PATH", help="compare a signed .app with this project")
        if command in ("preview", "run"):
            group = sub.add_mutually_exclusive_group(required=command == "run")
            group.add_argument("--watch", action="store_true", help="restart on successful rebuild (default for preview)")
            group.add_argument("--smoke", action="store_true", help="pass --smoke to a cooperating app and wait for exit")
            if command == "preview":
                group.add_argument("--once", action="store_true", help="run one preview without watching")
            sub.add_argument("--release", action="store_true")
        if command == "distribute":
            sub.add_argument("--dry-run", action="store_true", help="check the plan without signing or uploading")
            mode = sub.add_mutually_exclusive_group()
            mode.add_argument("--ad-hoc", action="store_true", help="local testing only")
            mode.add_argument("--notarize", action="store_true", help="submit the signed release to Apple's notary service")
            sub.add_argument("--keychain-profile", metavar="NAME", help="existing notarytool credentials profile")
    return cli


def main():
    installation = Installation(json.loads((SHARE / "project.json").read_bytes()))
    if sys.argv[1:2] in (["build"], ["run"]) and not {"--watch", "--smoke"}.intersection(sys.argv):
        # Preserve the Hirsel command parser, output and launch policy.
        # A generated project must be in sync even for plain build and run.
        directory = next((arg for arg in sys.argv[2:] if not arg.startswith("-")), ".")
        root = Path(directory).resolve()
        if (root / RECORD).is_file() and not {"--help", "-h", "--version"}.intersection(sys.argv):
            check_project(installation, root, describe(installation, root), check_grants=False)
        installation.engine(*sys.argv[1:])
        return
    args = parser().parse_args()
    if args.command == "create":
        create(installation, args)
        return
    root = Path(args.dir).resolve()
    relative(root)
    if args.command == "sync":
        sync(installation, root)
    elif args.command == "doctor":
        doctor(installation, root, args.signed_app)
    elif args.command in ("preview", "run"):
        preview(installation, root, args)
    elif args.command == "distribute":
        distribute(installation, root, args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, ProjectError, subprocess.TimeoutExpired, plistlib.InvalidFileException) as e:
        sys.exit(f"pyra: {e}")
    except KeyboardInterrupt:
        sys.exit(130)
