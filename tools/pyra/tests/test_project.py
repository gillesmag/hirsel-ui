"""Check the project companion without a Mac, signing identity or network."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "project"))
from checks import check_project, sandbox_guidance
import distribute
from plugins import FEATURES, bindings, needed_entitlements
from tooling import ProjectError, file_hashes


class Permissions(unittest.TestCase):
    def test_features_grant_only_selected_services(self):
        full = bindings("sample", "Sample", list(FEATURES))
        self.assertIn(b"DarwinLocation", full["app/hirsel.hcfg"])
        selected = bindings("sample", "Sample", ["maps", "video"])
        manifest = selected["app/hirsel.hcfg"]
        self.assertEqual(manifest.count(b'Foreign("'), 5)
        for word in (b"DarwinControls", b"DarwinLocation", b"DarwinCamera", b"ui_apple_darwin"):
            self.assertNotIn(word, manifest)
        self.assertIn(b"mac.maps.enable", selected["app/plugins.hirsel"])

    def test_microphone_sandbox_and_runtime_are_distinct(self):
        mic = "com.apple.security.device.microphone"
        audio = "com.apple.security.device.audio-input"
        self.assertEqual(needed_entitlements(["audio"], True, True), set())
        self.assertEqual(needed_entitlements(["microphone"], False, True), {audio})
        self.assertEqual(needed_entitlements(["microphone"], True, False), {mic})
        self.assertEqual(needed_entitlements(["microphone"], True, True), {mic, audio})

    def test_sandbox_guidance_respects_existing_permissions_and_never_grants_location(self):
        features = ["maps", "viewer", "bookmarks"]
        self.assertEqual(list(sandbox_guidance(features, {})), [])
        ent = {"com.apple.security.app-sandbox": True}
        notes = list(sandbox_guidance(features, ent))
        self.assertEqual(len(notes), 3)
        self.assertIn("network.client", notes[0])
        self.assertIn("user-selected.read-only", notes[1])
        self.assertIn("bookmarks.app-scope", notes[2])
        self.assertEqual(len(ent), 1)
        ent["com.apple.security.network.client"] = True
        ent["com.apple.security.files.bookmarks.app-scope"] = True
        for mode in ("read-write", "read-only"):
            self.assertEqual(list(sandbox_guidance(features, {
                **ent, f"com.apple.security.files.user-selected.{mode}": True})), [])

    def test_google_requires_the_actual_callback_scheme(self):
        with tempfile.TemporaryDirectory() as work:
            app = dict(identifier="app.example", binary="example", plugins=["google"], icon="",
                       provisioning_profile="", signing_identity="-", resources=[], swift_services=True, native_services=True,
                       google_sign_in=True, entitlements={},
                       info=dict(CFBundleExecutable="example", CFBundleIdentifier="app.example",
                                 CFBundlePackageType="APPL", GIDClientID="123.apps.googleusercontent.com"))
            inst = SimpleNamespace(config={"profiles": ["hirsel-google"], "features": []})
            with self.assertRaisesRegex(ProjectError, "reversed Google"):
                check_project(inst, Path(work), app, check_grants=False)
            app["info"]["CFBundleURLTypes"] = [{"CFBundleURLSchemes": "com.googleusercontent.apps.1234"}]
            with self.assertRaisesRegex(ProjectError, "reversed Google"):
                check_project(inst, Path(work), app, check_grants=False)
            app["info"]["CFBundleURLTypes"] = [{"CFBundleURLSchemes": ["com.googleusercontent.apps.123"]}]
            self.assertEqual(check_project(inst, Path(work), app, check_grants=False), ["google"])
            app["signing_identity"] = "Example"
            with self.assertRaisesRegex(ProjectError, "application-identifier"):
                check_project(inst, Path(work), app, check_grants=False)
            app["entitlements"]["com.apple.application-identifier"] = "PREFIX.app.example"
            with self.assertRaisesRegex(ProjectError, "keychain-access-groups"):
                check_project(inst, Path(work), app, check_grants=False)
            app["entitlements"]["keychain-access-groups"] = ["PREFIX.app.example"]
            self.assertEqual(check_project(inst, Path(work), app, check_grants=False), ["google"])

    def test_reject_links_below_template(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            (root / "nested").mkdir()
            (root / "nested" / "link").symlink_to(root, target_is_directory=True)
            with self.assertRaisesRegex(ProjectError, "symlink"):
                file_hashes(root)


class Notarization(unittest.TestCase):
    # The fake installation only provides names to verify each invocation.
    inst = SimpleNamespace(tool=lambda name: name)
    bundle = Path("My App.app")
    archive = Path("My App.zip")

    def test_local_and_debug_builds_cannot_be_submitted(self):
        app = dict(entitlements={}, signing_identity="-")
        args = SimpleNamespace(notarize=True, keychain_profile="test", ad_hoc=False)
        with self.assertRaisesRegex(ProjectError, "Developer ID"):
            distribute.validate_distribution(app, args)
        app["signing_identity"] = "Example"
        app["entitlements"]["com.apple.security.get-task-allow"] = True
        with self.assertRaisesRegex(ProjectError, "get-task-allow"):
            distribute.validate_distribution(app, args)

    @patch("distribute.execute")
    def test_no_staple_after_rejection_or_incomplete_response(self, execute):
        for result in (b'{"id":"test","status":"Invalid"}', b'{"id":"test"}',
                       b'{"status":"Accepted"}', b'[]'):
            execute.reset_mock()
            execute.return_value = result
            with self.assertRaises(ProjectError):
                distribute.notarize(self.inst, self.bundle, self.archive, "test")
            self.assertEqual(execute.call_count, 1)

    @patch("distribute.execute")
    def test_accepted_is_stapled_and_checked(self, execute):
        execute.return_value = b'{"id":"example","status":"Accepted"}'
        with contextlib.redirect_stdout(io.StringIO()):
            distribute.notarize(self.inst, self.bundle, self.archive, "test")
        self.assertEqual([x.args[0] for x in execute.call_args_list], [
            ["xcrun", "notarytool", "submit", "My App.zip", "--keychain-profile", "test",
             "--wait", "--output-format", "json"],
            ["xcrun", "stapler", "staple", "My App.app"],
            ["xcrun", "stapler", "validate", "My App.app"],
            ["syspolicy_check", "distribution", "My App.app"],
        ])


if __name__ == "__main__":
    unittest.main()
