#!/usr/bin/env python3
"""Unprivileged check of legacy/portable installation ownership routing."""
import os
import pathlib
import subprocess
import tempfile
import unittest

GUEST_TOOL = pathlib.Path(__file__).resolve().parents[1] / "GuestTool"
LEGACY = ("InstallLinuxGuest.sh", "InstallLinuxGuestFilesystem.sh")


class Ownership(unittest.TestCase):
    def run_script(self, name, entry, args):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            config = root / "etc/nanabox-guest"
            config.mkdir(parents=True)
            (root / "run/systemd/system").mkdir(parents=True)
            app = root / "opt/nanabox-gns"
            app.mkdir(parents=True)
            (app / "nanabox-guest-files").write_text("portable binary\n")
            if entry == "owner":
                (config / "owner").write_text("NanaBox.GuestServices.v1\n")
            elif entry == "dangling":
                (config / "owner").symlink_to(root / "not-present")
            elif entry == "state":
                (config / "install-state.json").write_text('{"Phase":"Installing"}\n')
            fake = root / "fake"
            fake.mkdir()
            for command, content in {
                "id": "echo 0\n",
                "stat": "case \"$2\" in %u) echo 0;; %a) echo 755;; %h) echo 1;; *) exit 99;; esac\n",
                "systemctl": "echo synthetic-systemctl >> \"$LOG\"; exit 98\n",
            }.items():
                executable = fake / command
                executable.write_text("#!/bin/sh\n" + content)
                executable.chmod(0o755)
            (root / "InstallLinuxGuestPackage.sh").write_text(
                "#!/bin/sh\nprintf 'portable:%s\\n' \"$*\"\n")
            script = root / name
            body = (GUEST_TOOL / name).read_text()
            for prefix in ("/etc", "/opt", "/run", "/var/lib", "/usr/local"):
                body = body.replace(prefix, str(root) + prefix)
            script.write_text(body)
            result = subprocess.run(["/bin/sh", str(script), *args], capture_output=True, text=True,
                                    env=dict(os.environ, LOG=str(root / "servicelog"),
                                             PATH=str(fake) + os.pathsep + os.environ["PATH"]),
                                    timeout=10)
            self.assertFalse((root / "servicelog").exists())
            self.assertEqual((app / "nanabox-guest-files").read_text(), "portable binary\n")
            return result

    def test_portable_owner_or_partial_metadata_refuses_both_legacy_routes(self):
        for script in LEGACY:
            for marker in ("owner", "dangling", "state"):
                with self.subTest(script=script, marker=marker):
                    reply = self.run_script(script, marker, ["--bad-fixture-option"])
                    self.assertEqual(reply.returncode, 1, reply.stderr)
                    self.assertIn("Use the portable package installer", reply.stderr)

    def test_explicit_portable_dispatch_is_not_blocked(self):
        reply = self.run_script(LEGACY[0], "owner", ["--offline-package", "/test-package"])
        self.assertEqual(reply.returncode, 0, reply.stderr)
        self.assertIn("portable:--offline-package /test-package", reply.stdout)

    def test_absent_marker_keeps_existing_legacy_validation(self):
        for script in LEGACY:
            with self.subTest(script=script):
                reply = self.run_script(script, "absent", ["--bad-fixture-option"])
                self.assertNotEqual(reply.returncode, 0)
                self.assertIn("Unknown option", reply.stderr)


if __name__ == "__main__":
    unittest.main()
