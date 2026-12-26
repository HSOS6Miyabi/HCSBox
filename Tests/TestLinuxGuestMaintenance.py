#!/usr/bin/env python3
"""Exercise the packaged unit's Python entry point without a running Guest VM."""
import hashlib
import shlex
import shutil
import io
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1] / "GuestTool"
ID = "1" * 32
JOB = "NanaBoxMaintenance-" + ID
OWNER = "NanaBox.GuestServices.v1"


class MaintenanceTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.work = self.root / "var/lib/nanabox-gns" / JOB
        self.config = self.root / "etc/nanabox-guest"
        self.binaries = self.root / "opt/nanabox-gns"
        self.manager_log = self.root / "manager.log"
        for directory in (self.work, self.config, self.binaries, self.root / "run"):
            directory.mkdir(parents=True)
        (self.work / "owner").write_text("NanaBox.GuestPackage." + ID)
        (self.config / "owner").write_text(OWNER)
        (self.config / "backend").write_text("systemd")
        (self.config / "services.json").write_text(json.dumps({
            "Version": 1, "Core": {"Enabled": True, "AllowShutdown": True},
            "Network": {"Enabled": True}, "Filesystem": {"Enabled": True, "AllowWrite": False},
            "Plan9": {"Enabled": False},
        }))
        self.previous = self.binaries / "nanabox-guest-tool"
        self.previous.write_text("old binary")
        self.previous.chmod(0o751)
        manager = self.root / "systemctl"
        manager.write_text("#!/bin/sh\n" +
                           'echo "$*" >> "' + str(self.manager_log) + '"\n' +
                           'case "$1" in show) echo ActiveState=active;; is-enabled) echo disabled; exit 1;; esac\n')
        manager.chmod(0o700)
        source = (ROOT / "GuestPackageLinux.h").read_text().split('R"PY(', 1)[1].split(')PY"', 1)[0]
        # Isolate the guest's managed files, current uid and manager transport.
        # Package parsing, shell dispatch, rollback, and status writes remain real.
        source = re.sub(r"(['\"])(/(?:etc|opt|run)/)", lambda m: m[1] + str(self.root) + m[2], source)
        source = (source.replace("info.st_uid == 0", "info.st_uid == os.getuid()")
                  .replace("[path] + list(path.parents)", "[path] + list(path.parents)[:-2]")
                  .replace("chown(snapshot, 0,", "chown(snapshot, os.getuid(),")
                  .replace("chown(temporary, 0,", "chown(temporary, os.getuid(),")
                  .replace("shutil.which('systemctl')", repr(str(manager))))
        installer = (ROOT / "InstallLinuxGuestPackage.sh").read_text()
        command = re.search(r"^ExecStart=/usr/bin/python3 -I (/.*maintenance\.py)$", installer, re.M)
        self.assertIsNotNone(command)
        deployed = command[1].replace("%i", ID)
        self.worker = self.root / deployed.lstrip("/")
        self.assertEqual(self.worker.parent, self.work)
        self.worker.write_text(source)

    def package(self, fail=False, corrupt=False):
        machine = platform.machine()
        arch = {"x86_64": "amd64", "amd64": "amd64", "arm64": "arm64", "aarch64": "arm64"}[machine]
        script = ('#!/bin/sh\n' +
                  '[ "$*" = "--backend systemd --allow-shutdown --enable-network --enable-guest-filesystem" ] || exit 3\n' +
                  'echo -n new > "' + str(self.previous) + '"\n' +
                  'chmod 700 "' + str(self.previous) + '"\n' +
                  ('exit 2\n' if fail else 'exit 0\n'))
        payload = {"architecture.txt": (arch + "\n").encode(), "InstallLinuxGuestPackage.sh": script.encode()}
        def sha(data):
            return hashlib.sha256(data).hexdigest()
        payload["package.json"] = json.dumps({
            "Version": 1, "Architecture": arch, "Linkage": "static-musl-and-cgo0",
            "Files": [{"Name": n, "Size": len(d), "SHA256": sha(d)} for n, d in payload.items()]
        }).encode()
        payload["SHA256SUMS"] = "".join(sha(payload[n]) + "  " + n + "\n" for n in sorted(payload)).encode()
        if corrupt:
            payload["InstallLinuxGuestPackage.sh"] += b"# corrupted"
        with tarfile.open(self.work / "package.tar.gz", "w:gz") as archive:
            for name, data in sorted(payload.items()):
                entry = tarfile.TarInfo(name)
                entry.size = len(data)
                archive.addfile(entry, io.BytesIO(data))

    def run_worker(self, operation, expect):
        (self.work / "operation").write_text(operation)
        action = {"upgrade": "Upgrade", "uninstall": "Uninstall"}[operation]
        # Match the synthetic job identity used by the package protocol.
        (self.work / "receipt-v1").write_text(
            "NanaBox.GuestPackage.Receipt.1." + ID + "." + action, encoding="ascii")
        result = subprocess.run([sys.executable, "-I", str(self.worker)], capture_output=True)
        self.assertEqual(result.returncode == 0, expect == "Success", result.stderr.decode())
        self.assertEqual((self.work / "result.txt").read_text(), expect)
        self.assertFalse(self.worker.exists())
        self.assertFalse((self.work / "operation").exists())
        self.assertFalse((self.work / "package.tar.gz").exists())

    def test_desktop_launcher_refuses_copied_media(self):
        source = (ROOT / "LinuxGuestDesktopInstaller.h").read_text()
        name = "Install-Guest-Tool.desktop"
        before, rest = source.split('R"desktop(', 1)[1].split(')desktop"', 1)
        locale, rest = rest.strip().split('R"desktop(', 1)
        locale = locale.strip()
        self.assertTrue(locale.startswith('"') and locale.endswith('"'))
        localized = bytes(locale[1:-1], "ascii").decode("unicode_escape").encode("latin1").decode("utf-8")
        self.assertEqual(localized, "\u5b89\u88c5 HCSBox \u5ba2\u4f53\u5de5\u5177\uff08\u7ec8\u7aef\uff09")
        (self.root / name).write_text(before + localized + rest.split(')desktop"', 1)[0])
        if shutil.which("desktop-file-validate"):
            subprocess.run(["desktop-file-validate", str(self.root / name)], check=True)
        launcher = self.root / "launch-install.sh"
        launcher.write_text(source.split('R"shell(', 1)[1].split(')shell"', 1)[0])
        (self.root / "install.sh").write_text("exit 42\n")
        (self.root / "tools.tgz").touch()
        result = subprocess.run(["sh", str(launcher)], input="y\n", capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("original, read-only HCSBox installer", result.stderr)

    def test_cli_help_is_available_without_elevation(self):
        result = subprocess.run(["sh", str(ROOT / "InstallLinuxGuestPackage.sh"), "--help"],
                                capture_output=True, text=True, check=True)
        self.assertIn("Usage:", result.stdout)
        self.assertIn("--enable-guest-filesystem", result.stdout)

    def test_cli_repeat_install_preserves_configuration_and_provisions_unit(self):
        local = self.root / "fixture-package"
        bin_dir = local / "bin"
        bin_dir.mkdir(parents=True)
        mock = self.root / "fixture-bin"
        mock.mkdir()
        etc = self.root / "etc/systemd/system"
        etc.mkdir(parents=True)
        (self.root / "run/systemd/system").mkdir(parents=True)
        service = etc / "nanabox-guest-bundle.service"
        service.write_text("# Managed by NanaBox Guest Services v1\n")
        mock_programs = {
            "id": "printf '0\\n'",
            "stat": 'if [ "$1" = -c ] && [ "$2" = %u ]; then printf "0\\n"; else exec /usr/bin/stat "$@"; fi',
            "systemctl": 'case "$*" in\n'
                + '"show --property=FragmentPath nanabox-guest-bundle.service") echo '
                + shlex.quote("FragmentPath=" + str(service)) + ';;\n'
                + '"show --property=DropInPaths nanabox-guest-bundle.service") echo DropInPaths=;;\n'
                + 'is-active*) exit 1;;\n'
                + 'esac',
        }
        for name, body in mock_programs.items():
            executable = mock / name
            executable.write_text("#!/bin/sh\n" + body + "\n")
            executable.chmod(0o700)
        named_files = ["package.json", "License.md", "LinuxGuestCompatibility.md",
                       "LinuxGuestLifecycle.md", "GpuGuestDeployment.md",
                       "LinuxGuestInstallation.example.json", "UninstallLinuxGuestPackage.sh",
                       "GuestGpuEnvironmentCompatibility.sh", "nanabox-guest-service.sh"]
        for name in named_files:
            (local / name).write_text("fixture\n")
        machine = platform.machine()
        arch = {"x86_64": "amd64", "amd64": "amd64", "arm64": "arm64", "aarch64": "arm64"}[machine]
        (local / "architecture.txt").write_text(arch + "\n")
        for name in ("nanabox-guest-tool", "nanabox-guest-supervisor",
                     "nanabox-guest-files", "nanabox-plan9"):
            executable = bin_dir / name
            executable.write_text("#!/bin/sh\nexit 0\n")
            executable.chmod(0o700)
        installer = local / "InstallLinuxGuestPackage.sh"
        source = (ROOT / installer.name).read_text()
        source = re.sub(r"/(?:etc|run|var|opt)(?![a-zA-Z0-9_])", lambda m: str(self.root) + m[0], source)
        # Don't walk out of the fixture into the shared /tmp directory.
        source = source.replace('[ "$path" != / ]',
                                '[ "$path" != ' + shlex.quote(str(self.root)) + ' ]')
        source = source.replace("PATH=/usr/sbin:/usr/bin:/sbin:/bin",
                                "PATH=" + shlex.quote(str(mock)) + ":/usr/sbin:/usr/bin:/sbin:/bin")
        installer.write_text(source)
        names = sorted(p.relative_to(local) for p in local.rglob("*") if p.is_file())
        (local / "SHA256SUMS").write_text("".join(
            hashlib.sha256((local / n).read_bytes()).hexdigest() + "  " + str(n) + "\n"
            for n in names))
        before = (self.config / "services.json").read_bytes()
        result = subprocess.run(["sh", str(installer)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.config / "services.json").read_bytes(), before)
        self.assertEqual((self.config / "backend").read_text(), "systemd\n")
        unit = etc / "nanabox-guest-maintenance@.service"
        self.assertIn("ExecStart=/usr/bin/python3 -I", unit.read_text())
        self.assertIn("NanaBoxMaintenance-%i/maintenance.py", unit.read_text())

    def test_upgrade(self):
        self.package()
        self.run_worker("upgrade", "Success")
        self.assertEqual(self.previous.read_text(), "new")

    def test_failed_upgrade_restores_previous_binary_and_restarts(self):
        self.package(fail=True)
        self.run_worker("upgrade", "Failed")
        self.assertEqual(self.previous.read_text(), "old binary")
        self.assertEqual(self.previous.stat().st_mode & 0o777, 0o751)
        self.assertEqual(self.manager_log.read_text().splitlines()[-4:], [
            "stop nanabox-guest-bundle.service", "daemon-reload",
            "disable nanabox-guest-bundle.service", "start nanabox-guest-bundle.service"])

    def test_package_verification_failure_leaves_bundle_intact(self):
        self.package(corrupt=True)
        self.run_worker("upgrade", "Failed")
        self.assertEqual(self.previous.read_text(), "old binary")
        self.assertFalse(self.manager_log.exists())

    def test_uninstall_dispatch_keeps_job_result(self):
        uninstaller = self.binaries / "uninstall-guest-package"
        uninstaller.write_text('rm -- "' + str(self.previous) + '"\n')
        guest_data = self.root / "user-data"
        guest_data.write_text("keep")
        self.run_worker("uninstall", "Success")
        self.assertFalse(self.previous.exists())
        self.assertEqual(guest_data.read_text(), "keep")


if __name__ == "__main__":
    unittest.main()
