#!/usr/bin/env python3
"""Unprivileged, path-remapped fixture. Never invokes the installed systemctl."""
import os
import pathlib
import subprocess
import tempfile
import unittest

INSTALLER = pathlib.Path(__file__).resolve().parents[1] / "GuestTool" / "InstallLinuxGuestFilesystem.sh"
SYSTEMCTL = r"""#!/bin/sh
set -eu
case "$1" in
 show) printf 'FragmentPath='; if [ -e "$UNIT" ]; then printf '%s' "$UNIT"; fi; printf '\n';;
 is-enabled) cat "$STATE/enabled"; test "$(cat "$STATE/enabled")" = enabled;;
 is-active)
   if [ "${2:-}" = --quiet ]; then
     test "$FAIL" != yes && test "$(cat "$STATE/active")" = active
   else
     cat "$STATE/active"; test "$(cat "$STATE/active")" = active
   fi;;
 stop) echo inactive > "$STATE/active";;
 disable) echo disabled > "$STATE/enabled"; echo inactive > "$STATE/active";;
 daemon-reload) :;;
 enable)
   echo enabled > "$STATE/enabled"
   if [ "${2:-}" = --now ]; then echo active > "$STATE/active"; fi;;
 start) echo active > "$STATE/active";;
 *) exit 42;;
esac
"""


class Installer(unittest.TestCase):
    def install(self, existing, enabled, activity, fail):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            etc = root / "etc/systemd/system"
            app = root / "opt/nanabox-gns"
            state = root / "state"
            binpath = root / "bin"
            for folder in (etc, app, state, binpath):
                folder.mkdir(parents=True)
            (state / "enabled").write_text(enabled + "\n")
            (state / "active").write_text(activity + "\n")
            unit = etc / "nanabox-guest-files.service"
            target = app / "nanabox-guest-files"
            original_unit = "# Managed by NanaBox Guest Filesystem\nold settings\n"
            if existing:
                unit.write_text(original_unit)
                target.write_text("old binary\n")
            def executable(path, text):
                path.write_text(text)
                path.chmod(0o755)
            executable(app / "nanabox-guest-tool", "#!/bin/sh\nexit 0\n")
            source = root / "new binary"
            executable(source, "#!/bin/sh\nexit 0\n# new binary\n")
            executable(binpath / "systemctl", SYSTEMCTL)
            executable(binpath / "id", "#!/bin/sh\necho 0\n")
            executable(binpath / "chown", "#!/bin/sh\nexit 0\n")
            executable(binpath / "stat", "#!/bin/sh\ncase $2 in %u) echo 0;; %a) echo 755;; *) exit 9;; esac\n")
            executable(binpath / "install", "#!/bin/sh\nshift 7\ncp -- \"$1\" \"$2\" && chmod 755 \"$2\"\n")
            script = root / "installer.sh"
            # Remap every absolute writable path before execution; fake tools
            # assert only deterministic systemd state in this temporary directory.
            script.write_text(INSTALLER.read_text().replace("/etc", str(root / "etc"))
                              .replace("/opt", str(root / "opt")))
            env = dict(os.environ, UNIT=str(unit), STATE=str(state), FAIL="yes" if fail else "no",
                       PATH=str(binpath) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(["/bin/sh", str(script), "--executable", str(source)],
                                    env=env, capture_output=True, text=True, timeout=10)
            if fail:
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("restored the prior installation", result.stderr)
                self.assertEqual(unit.exists(), existing)
                self.assertEqual(target.exists(), existing)
                if existing:
                    self.assertEqual(unit.read_text(), original_unit)
                    self.assertEqual(target.read_text(), "old binary\n")
                self.assertEqual((state / "enabled").read_text().strip(), enabled)
                self.assertEqual((state / "active").read_text().strip(), activity)
            else:
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("new binary", target.read_text())
                self.assertIn("ReadOnlyPaths=/", unit.read_text())
                self.assertEqual((state / "active").read_text().strip(), "active")
            self.assertFalse(list(etc.glob(".nanabox-*")))
            self.assertFalse(list(app.glob(".guest-*")))

    def test_upgrade_rolls_back_enabled_running(self):
        self.install(True, "enabled", "active", True)

    def test_upgrade_rolls_back_disabled_running(self):
        self.install(True, "disabled", "active", True)

    def test_upgrade_rolls_back_enabled_stopped(self):
        self.install(True, "enabled", "inactive", True)

    def test_new_install_rolls_back(self):
        self.install(False, "disabled", "inactive", True)

    def test_success_keeps_new_binary_and_readonly_unit(self):
        self.install(True, "enabled", "active", False)


if __name__ == "__main__":
    unittest.main()
