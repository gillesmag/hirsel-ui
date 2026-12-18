"""Local archive export and explicit opt-in notarization."""
import json
import os
from pathlib import Path
import tempfile

from bundle import build_stage, stage_directory, verify_bundle
from checks import check_project
from tooling import ProjectError, atomic, describe, digest, execute, relative


def validate_distribution(app, args):
    profile = args.keychain_profile
    if args.notarize != (profile is not None):
        raise ProjectError("Use --notarize and --keychain-profile NAME together")
    if profile is not None and (not profile.strip() or profile.startswith("-") or "\n" in profile):
        raise ProjectError("Expected the name of a saved notarytool credentials profile")
    if app["entitlements"].get("com.apple.security.get-task-allow") is True:
        raise ProjectError("Remove com.apple.security.get-task-allow from release entitlements")
    if app["signing_identity"] == "-":
        if not args.ad_hoc:
            raise ProjectError("Set [macos].signing_identity to a Developer ID Application identity, "
                               "or use --ad-hoc for a local test")
    elif args.ad_hoc:
        raise ProjectError("--ad-hoc requires signing_identity = \"-\" to avoid using a real signing identity")


def archive(inst, bundle, path):
    execute([inst.tool("ditto"), "-c", "-k", "--sequesterRsrc", "--keepParent", str(bundle), str(path)])


def notarize(inst, bundle, zip_path, profile):
    xcrun = inst.tool("xcrun")
    result = execute([xcrun, "notarytool", "submit", str(zip_path), "--keychain-profile", profile,
                      "--wait", "--output-format", "json"], quiet=True)
    response = json.loads(result)
    if not isinstance(response, dict) or not response.get("id"):
        raise ProjectError("Missing or invalid submission identifier in notarytool response")
    if response.get("status") != "Accepted":
        raise ProjectError(f"Apple did not accept submission {response.get('id', '(unknown)')}: "
                           f"{response.get('status', 'no status')}")
    print(f"Apple accepted submission {response['id']}. Stapling the ticket.")
    execute([xcrun, "stapler", "staple", str(bundle)])
    execute([xcrun, "stapler", "validate", str(bundle)])
    execute([inst.tool("syspolicy_check"), "distribution", str(bundle)])


def distribute(inst, root, args):
    app = describe(inst, root)
    validate_distribution(app, args)
    check_project(inst, root, app, hardened=app["hardened_archive"])
    output = stage_directory("distribution")
    mode = "local ad hoc" if args.ad_hoc else "Developer ID Application"
    suffix = "-local" if args.ad_hoc else ""
    target = output / (app["name"] + suffix + ".zip")
    runtime = "hardened runtime" if app["hardened_archive"] else "local Swift host without hardened runtime"
    print(f"{mode} | {runtime} | {relative(target)}", flush=True)
    if args.dry_run:
        if args.notarize:
            print("Plan includes submission to Apple, stapling, validation and repackaging.")
        print("Dry run complete. No signing, packaging or submission performed.")
        return
    bundle = build_stage(inst, root, app, "distribution")
    verify_bundle(inst, app, bundle, root=root, distribution=True)
    with tempfile.TemporaryDirectory(dir=output) as temp:
        path = Path(temp) / target.name
        archive(inst, bundle, path)
        if args.notarize:
            notarize(inst, bundle, path, args.keychain_profile)
            verify_bundle(inst, app, bundle, root=root, distribution=True)
            path.unlink()
            archive(inst, bundle, path)
        unpacked = Path(temp) / "check"
        execute([inst.tool("ditto"), "-x", "-k", str(path), str(unpacked)])
        verify_bundle(inst, app, unpacked / bundle.name, root=root, distribution=True)
        if args.notarize:
            execute([inst.tool("xcrun"), "stapler", "validate", str(unpacked / bundle.name)])
        sha = digest(path)
        os.replace(path, target)
        atomic(target.with_suffix(".zip.sha256"), f"{sha}  {target.name}\n".encode())
    print(f"Wrote {relative(target)}\nSHA-256 {sha}")
    if args.ad_hoc:
        print("Local test archive only. Ad hoc signatures are not suitable for distribution.")
    elif not args.notarize:
        print("Signed locally. To submit to Apple use --notarize --keychain-profile NAME.")
