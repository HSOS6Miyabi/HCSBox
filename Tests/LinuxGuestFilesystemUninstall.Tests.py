#!/usr/bin/env python3
"""Run the real script with remapped paths and a fake systemctl."""
import os
import pathlib
import subprocess
import tempfile
import unittest

UNINSTALLER = pathlib.Path(__file__).resolve().parents[1] / "GuestTool" / "UninstallLinuxGuest.sh"
SYSTEMCTL = r"""#!/bin/sh
printf '%s\n' "$*" >> "$LOG"
case "$1" in
    cat) [ "$2" = nanabox-guest-files.service ] && [ "$CAT_VISIBLE" = yes ];;
    show)
        [ "$SHOW_ERROR" != yes ] || exit 1
        printf 'FragmentPath=%s\n' "$FRAGMENT";;
    disable|daemon-reload) exit 0;;
    *) exit 30;;
esac
"""


class Uninstall(unittest.TestCase):
    def run_case(self, unit_kind, fragment="", *, show_error=False, cat_visible=False, success=False, error=""):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            etc = root / "etc/systemd/system"
            app = root / "opt/nanabox-gns"
            binary = root / "bin"
            for path in (etc, app, binary):
                path.mkdir(parents=True)
            unit = etc / "nanabox-guest-files.service"
            target = app / "nanabox-guest-files"
            core = app / "nanabox-guest-tool"
            core.write_text("core\n")
            if unit_kind != "absent":
                target.write_text("optional binary\n")
            if unit_kind == "managed":
                unit.write_text("# Managed by NanaBox Guest Filesystem\n")
            elif unit_kind == "dangling":
                unit.symlink_to(root / "missing-unit")
            for name, text in {"systemctl": SYSTEMCTL, "id": "#!/bin/sh\necho 0\n",
                               "stat": "#!/bin/sh\ncase $2 in %u) echo 0;; %a) echo 755;; *) exit 9;; esac\n"}.items():
                case_file = binary / name
                case_file.write_text(text)
                case_file.chmod(0o755)
            script = root / "uninstaller.sh"
            body = UNINSTALLER.read_text()
            for prefix in ("/etc", "/opt", "/usr/local", "/var/lib"):
                body = body.replace(prefix, str(root) + prefix)
            script.write_text(body)
            log = root / "actions"
            env = dict(os.environ, LOG=str(log), PATH=str(binary) + os.pathsep + os.environ["PATH"],
                       FRAGMENT=str(unit) if fragment == "owned" else fragment,
                       SHOW_ERROR="yes" if show_error else "no", CAT_VISIBLE="yes" if cat_visible else "no")
            result = subprocess.run(["/bin/sh", str(script)], env=env, capture_output=True, text=True, timeout=10)
            actions = log.read_text().splitlines() if log.exists() else []
            if success:
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertFalse(core.exists())
                self.assertFalse(unit.exists())
                self.assertFalse(target.exists())
                self.assertEqual("disable --now nanabox-guest-files.service" in actions, unit_kind == "managed")
            else:
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn(error, result.stderr)
                self.assertTrue(core.exists())
                self.assertEqual(target.exists(), unit_kind != "absent")
                self.assertEqual(unit.is_symlink(), unit_kind == "dangling")
                self.assertEqual(unit.is_file(), unit_kind == "managed")
                self.assertTrue(all(not a.startswith(("disable", "daemon-reload")) for a in actions))

    def test_managed_unit_uses_fragment_proof_when_cat_unavailable(self):
        self.run_case("managed", "owned", success=True)

    def test_managed_unit_without_systemd_identity_leaves_core_untouched(self):
        self.run_case("managed", show_error=True, error="Cannot establish the systemd service identity")

    def test_dangling_unit_link_is_not_treated_as_absent(self):
        self.run_case("dangling", error="Refusing to remove an unrecognized guest filesystem service")

    def test_existing_unit_with_foreign_fragment_keeps_core(self):
        self.run_case("managed", "/foreign/nanabox-guest-files.service", error="Foreign guest filesystem service unit")

    def test_foreign_unit_detected_by_cat_keeps_core(self):
        self.run_case("absent", cat_visible=True, error="Refusing to remove an unrecognized guest filesystem service")

    def test_no_optional_installation_keeps_normal_uninstall_path(self):
        self.run_case("absent", success=True)


if __name__ == "__main__":
    unittest.main()
