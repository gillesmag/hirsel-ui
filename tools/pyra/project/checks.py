"""Preflight checks for installed grants, app configuration and permissions."""
import json
from pathlib import Path
import platform
import plistlib
import re

from bundle import verify_bundle
from plugins import (APPLE, DEVICES, FEATURES, IDENTIFIER, PURPOSES, SURFACES,
                     capability, managed, needed_entitlements, sandbox_defaults)
from tooling import ProjectError, RECORD, describe, execute, relative


def sandbox_guidance(features, entitlements):
    if entitlements.get("com.apple.security.app-sandbox") is not True:
        return
    for key, purpose in sandbox_defaults(features).items():
        if entitlements.get(key) is True:
            continue
        if key.endswith(".read-only") and entitlements.get("com.apple.security.files.user-selected.read-write") is True:
            continue
        yield f'If the app needs {purpose}, set "{key}" = true in [macos.entitlements].'


def validate_grants(installation, root, app):
    """Use the compiler's checked entry point rather than matching manifest comments."""
    package = root / app["package"]
    try:
        data = installation.compiler("inspect", relative(package), "--frozen", "--json", quiet=True)
    except ProjectError:
        # The JSON inspection format puts diagnostics on stdout. Ask the
        # compiler for human-readable errors, retaining its read-only policy.
        installation.compiler("check", relative(package), "--frozen")
        raise
    modules = json.loads(data)["result"]["modules"]
    mains = [item["signature"] for mod in modules for item in mod["items"]
             if item["name"] == "main" and item["kind"] == "function" and mod["path"] == ["main"]]
    if len(mains) != 1:
        raise ProjectError("Expected a pub fn main in the main module")
    signature = mains[0]
    declared = set(re.findall(r"Foreign\[[\w.]*\.(Darwin\w+)\]", signature))
    actual = {k for k in FEATURES if "Darwin" + capability(k)[2] in declared}
    missing = set(app["plugins"]) - actual
    if missing:
        raise ProjectError("Missing entry point grants for " + ", ".join(sorted(missing)) +
                           ". Check hirsel.hcfg and main.hirsel or run pyra sync.")
    return actual


def has_text(value):
    return isinstance(value, str) and bool(value.strip())


def check_project(inst, root, app, *, hardened=False, check_grants=True):
    """Shared preflight. This never prompts for access or attempts a service call."""
    errors = []
    features = set(app["plugins"])
    if (root / RECORD).exists() or (root / RECORD).is_symlink():
        _, code = managed(root, app)
        if any(data != (root / name).read_bytes() for name, data in code.items()):
            raise ProjectError("The generated entry point is stale. Run pyra sync first.")
    if check_grants:
        features |= validate_grants(inst, root, app)
    info, ent = app["info"], app["entitlements"]
    for field, key in (("CFBundleExecutable", "binary"), ("CFBundleIdentifier", "identifier")):
        if info.get(field) != app[key]:
            errors.append(f"{field} in [macos.info] conflicts with [app].{key}")
    if not re.fullmatch(IDENTIFIER, app["identifier"]):
        errors.append("Use a reverse-DNS bundle identifier, for example dev.example.atlas")
    if info.get("CFBundlePackageType") != "APPL":
        errors.append("Expected CFBundlePackageType = APPL")
    for item in [*app["resources"], app["icon"], app["provisioning_profile"]]:
        if not item:
            continue
        path = root / item
        if not path.exists() or path.is_symlink() or item == app["icon"] and not path.is_file():
            errors.append(f"Missing resource, invalid file or symlink at {item}")
        elif path.name.endswith(".xcprivacy"):
            try:
                if not isinstance(plistlib.loads(path.read_bytes()), dict):
                    errors.append(f"{item} must be a property list dictionary")
            except (ValueError, plistlib.InvalidFileException):
                errors.append(f"Cannot parse privacy manifest at {item}")
    if app["provisioning_profile"]:
        path = root / app["provisioning_profile"]
        if not path.is_file() or not 0 < path.stat().st_size <= 16 << 20:
            errors.append("Expected a non-empty provisioning profile up to 16 MiB")
    if features.intersection(APPLE) and not app["swift_services"]:
        errors.append("Swift service grants require [macos].swift_services = true")
    if "google" in features and not app["google_sign_in"]:
        errors.append("The Google grant requires [macos].google_sign_in = true")
    if features.intersection((*SURFACES, "auth", "login")) and not app["native_services"]:
        errors.append("Specialized view or authentication grants require [macos].native_services = true")
    profile = ("hirsel-google" if app["google_sign_in"] else "hirsel-swift" if app["swift_services"]
               else "hirsel-macos" if app["native_services"] else "hirsel")
    if profile not in inst.config["profiles"]:
        flag = {"hirsel-swift": " --with-swift-services", "hirsel-google": " --with-google-sign-in"}.get(profile, "")
        errors.append(f"Missing {profile} profile. Use the packaged compiler and tools/pyra/install.sh{flag}")
    missing = features.intersection(DEVICES).difference(inst.config["features"])
    if missing:
        errors.append("Install the requested services with tools/pyra/install.sh --with-apple-services=" +
                      ",".join(sorted(features.intersection(DEVICES))))
    for feature in sorted(features.intersection(PURPOSES)):
        key = PURPOSES[feature]
        if feature == "calendar" and has_text(info.get("NSCalendarsWriteOnlyAccessUsageDescription")):
            continue
        if not has_text(info.get(key)):
            errors.append(f"Describe {feature} access in [macos.info].{key}")
    sandbox = ent.get("com.apple.security.app-sandbox") is True
    for key in sorted(needed_entitlements(features, sandbox, hardened)):
        if ent.get(key) is not True:
            errors.append(f'Missing [macos.entitlements] "{key}" = true')
    if "google" in features:
        client = info.get("GIDClientID")
        schemes = info.get("CFBundleURLTypes", [])
        if not has_text(client) or not re.fullmatch(r"[a-z0-9-]+\.apps\.googleusercontent\.com", client):
            errors.append("Set GIDClientID in [macos.info] to your macOS Google client ID")
        elif not isinstance(schemes, list) or not any(
                isinstance(row, dict) and isinstance(row.get("CFBundleURLSchemes"), list)
                and ".".join(reversed(client.split("."))) in row["CFBundleURLSchemes"]
                for row in schemes):
            errors.append("Register the reversed Google client ID in [macos].url_schemes")
    if features.intersection({"google", "keychain"}) and app["signing_identity"] != "-":
        group = ent.get("com.apple.application-identifier")
        groups = ent.get("keychain-access-groups")
        if not has_text(group) or not re.fullmatch(r"[a-zA-Z0-9]+\." + re.escape(app["identifier"]), group):
            errors.append("Set com.apple.application-identifier to the provisioned prefix and bundle identifier")
        elif ("google" in features or groups is not None) and (not isinstance(groups, list) or group not in groups):
            errors.append("Include the app's own application identifier in keychain-access-groups")
    if "icloud" in features:
        kv = ent.get("com.apple.developer.ubiquity-kvstore-identifier")
        services = ent.get("com.apple.developer.icloud-services")
        containers = ent.get("com.apple.developer.icloud-container-identifiers")
        valid_store = has_text(kv) and "*" not in kv and "$(" not in kv
        valid_cloud = (isinstance(services, list) and "CloudKit" in services and isinstance(containers, list)
                       and any(has_text(i) and i.startswith("iCloud.") and "*" not in i for i in containers))
        if not (valid_cloud or valid_store):
            errors.append("Provide a concrete iCloud key-value store identifier or CloudKit service and container")
        if app["signing_identity"] == "-" or not app["provisioning_profile"]:
            errors.append("iCloud requires a signing identity and an appropriate provisioning profile")
    if errors:
        raise ProjectError("\n".join(errors))
    return sorted(features)


def check_vendor(root):
    # Loaded from the pinned project tool. No imports from vendor/.
    import archive_pins
    vendor = root / "vendor"
    if vendor.is_symlink() or not vendor.is_dir():
        raise ProjectError("Expected the generated app's local vendor/ directory")
    for package in ("ui_host_darwin", "ui_login_darwin", "ui_apple_darwin"):
        try:
            archive_pins.check(vendor / package, quiet=True)
        except SystemExit as exc:
            raise ProjectError(str(exc)) from exc


def doctor(inst, root, signed_app=None):
    for pin in inst.config["pins"]:
        inst.tool(pin)
    inst.sdk()
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        raise ProjectError("This host requires Apple Silicon and a native terminal")
    sdk = execute([inst.tool("xcrun"), "--sdk", "macosx", "--show-sdk-version"], quiet=True).decode().strip()
    version = inst.compiler("--version", quiet=True).decode().splitlines()[0]
    print(f"{version} | macOS {platform.mac_ver()[0]} arm64 | SDK {sdk}")
    print("Verified installer pins and offline UI snapshot.")
    print("Profiles " + ", ".join(k for k in inst.config["profiles"] if k.startswith("hirsel")))
    print("Apple service extensions " + (", ".join(inst.config["features"]) or "none"))
    if not (root / "pyra.toml").is_file() and root == Path.cwd() and signed_app is None:
        print("No pyra.toml here. Use pyra doctor DIR to check an app.")
        return
    app = describe(inst, root)
    minimum = app["info"].get("LSMinimumSystemVersion")
    if not has_text(minimum) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", minimum):
        raise ProjectError("Invalid LSMinimumSystemVersion")
    def parse(v):
        return tuple(int(n) for n in (v.split(".") + ["0", "0"])[:3])
    if parse(minimum) > parse(platform.mac_ver()[0]):
        raise ProjectError(f"This app requires macOS {minimum}")
    if app["native_services"] and (parse(minimum) < (26, 0, 0) or parse(sdk) < (26, 0, 0)):
        raise ProjectError("The extended host targets macOS 26.0 or later and requires SDK 26 or later")
    if app["swift_services"]:
        swift = execute([inst.tool("xcrun"), "swiftc", "--version"], quiet=True).decode().splitlines()[0]
        print(swift)
    if (root / RECORD).is_file():
        check_vendor(root)
        print("Verified the project's native archive pins.")
    features = check_project(inst, root, app)
    inst.compiler("check", relative(root / app["package"]), "--frozen", quiet=True)
    print(f"{app['name']} ({app['identifier']}) | " + (", ".join(features) or "core window, GPU and text"))
    for note in sandbox_guidance(features, app["entitlements"]):
        print(note)
    if app["signing_identity"] == "-":
        print("Ad hoc signing for local development. Distribution needs a Developer ID Application identity.")
        if "keychain" in features or "google" in features:
            print("Live Keychain and Google checks require a provisioned application identifier and Apple signing.")
    if signed_app is not None:
        path = Path(signed_app).absolute()
        verify_bundle(inst, app, path, root=root)
        print(f"Verified signature, entitlements and bundle inputs for {path.name}.")
    print("Project, grants, usage descriptions and resources checked. Device authorization remains a runtime choice.")
