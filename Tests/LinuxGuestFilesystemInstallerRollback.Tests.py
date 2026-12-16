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
printf '%s\n' "$*" >> "$STATE/actions"
case "$1" in
 show) printf 'FragmentPath='; if [ -e "$UNIT" ]; then printf '%s' "$UNIT"; fi; printf '\n';;
 is-enabled) cat "$STATE/enabled"; test "$(cat "$STATE/enabled")" = enabled;;
 is-active)
   if [ "${2:-}" = --quiet ]; then
     test "$FAIL" != readiness && test "$FAIL" != rollback-stop &&
       test "$(cat "$STATE/active")" = active
   else
     cat "$STATE/active"; test "$(cat "$STATE/active")" = active
   fi;;
 stop)
   if [ "$FAIL" = rollback-stop ] && grep -Fq 'After=local-fs.target' "$UNIT"; then exit 4; fi
   echo inactive > "$STATE/active"
   case "$FAIL" in
     stop-HUP|stop-INT|stop-TERM) kill -s "${FAIL#stop-}" "$PPID";;
     stop-error) exit 8;;
   esac;;
 disable) echo disabled > "$STATE/enabled"; echo inactive > "$STATE/active";;
 daemon-reload)
   if [ "$FAIL" = reload ] && [ ! -e "$STATE/reload-failed" ]; then
     touch "$STATE/reload-failed"; exit 5
   fi;;
 enable)
   echo enabled > "$STATE/enabled"
   if [ "${2:-}" = --now ]; then
     echo active > "$STATE/active"
     if [ "$FAIL" = enable ]; then exit 6; fi
   fi;;
 start) echo active > "$STATE/active";;
 *) exit 42;;
esac
"""


class Installer(unittest.TestCase):
    def install(self, existing, enabled, activity, failure=""):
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
            env = dict(os.environ, UNIT=str(unit), STATE=str(state), FAIL=failure,
                       PATH=str(binpath) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(["/bin/sh", str(script), "--executable", str(source)],
                                    env=env, capture_output=True, text=True, timeout=10)
            if failure.startswith("stop-"):
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertEqual(unit.read_text(), original_unit)
                self.assertEqual(target.read_text(), "old binary\n")
                self.assertEqual((state / "enabled").read_text().strip(), enabled)
                self.assertEqual((state / "active").read_text().strip(), activity)
                self.assertIn("restarted the unchanged prior service", result.stderr)
                self.assertEqual((state / "actions").read_text().splitlines()[-2:],
                                 ["stop nanabox-guest-files.service", "start nanabox-guest-files.service"])
            elif failure == "rollback-stop":
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("rollback requires repair", result.stderr)
                self.assertNotIn("restored the prior installation", result.stderr)
                saved_unit, = etc.glob(".nanabox-guest-files-backup.*")
                saved_bin, = app.glob(".guest-files-backup.*")
                self.assertEqual(saved_unit.read_text(), original_unit)
                self.assertEqual(saved_bin.read_text(), "old binary\n")
                self.assertIn("new binary", target.read_text())
                self.assertIn("After=local-fs.target", unit.read_text())
                return
            elif failure == "unsupported-state":
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("Cannot preserve the existing filesystem enablement state", result.stderr)
                self.assertEqual(unit.read_text(), original_unit)
                self.assertEqual(target.read_text(), "old binary\n")
                self.assertEqual((state / "actions").read_text().splitlines(),
                                 ["show --property=FragmentPath nanabox-guest-files.service",
                                  "is-enabled nanabox-guest-files.service",
                                  "is-active nanabox-guest-files.service"])
            elif failure:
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
        self.install(True, "enabled", "active", "readiness")

    def test_upgrade_rolls_back_disabled_running(self):
        self.install(True, "disabled", "active", "readiness")

    def test_upgrade_rolls_back_enabled_stopped(self):
        self.install(True, "enabled", "inactive", "readiness")

    def test_new_install_rolls_back(self):
        self.install(False, "disabled", "inactive", "readiness")

    def test_upgrade_rolls_back_if_first_daemon_reload_fails(self):
        self.install(True, "enabled", "active", "reload")

    def test_install_clears_partial_enable_if_activation_fails(self):
        self.install(False, "disabled", "inactive", "enable")

    def test_rollback_stop_failure_preserves_repair_backups(self):
        self.install(True, "enabled", "active", "rollback-stop")

    def test_unsupported_enablement_refuses_before_mutation(self):
        self.install(True, "masked", "inactive", "unsupported-state")

    def test_signal_after_stop_side_effect_preserves_prior_service(self):
        for signal in ("HUP", "INT", "TERM"):
            with self.subTest(signal=signal):
                self.install(True, "enabled", "active", "stop-" + signal)

    def test_failed_stop_after_side_effect_preserves_prior_service(self):
        self.install(True, "disabled", "active", "stop-error")

    def test_success_keeps_new_binary_and_readonly_unit(self):
        self.install(True, "enabled", "active")


if __name__ == "__main__":
    unittest.main()
