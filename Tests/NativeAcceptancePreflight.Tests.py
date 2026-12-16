#!/usr/bin/env python3
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid

sys.dont_write_bytecode = True
from NativeAcceptanceHostFixtures import add_asset, add_host_assets, fake_pe, package
from NativeAcceptancePreflight import HOST_CASE

CLI = Path(__file__).with_name("NativeAcceptancePreflight.py")


class Preflight(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.lab = uuid.uuid4().hex
        self.root = Path(self.tmp.name).resolve() / ("HCSBox-Acceptance-" + self.lab)
        (self.root / "inputs").mkdir(parents=True)
        self.manifest = self.root / "acceptance.json"
        self.spec = {"schema": 1, "lab_id": self.lab, "source_commit": "ab" * 20, "inputs": {}}

    def artifact(self, role, content=None):
        content = role.encode() if content is None else content
        path = self.root / "inputs" / role
        path.write_bytes(content)
        self.spec["inputs"][role] = {"path": "inputs/" + role, "sha256": hashlib.sha256(content).hexdigest()}
        return path

    def invoke(self, raw=None, source=None):
        self.manifest.write_text(raw if raw is not None else json.dumps(self.spec), encoding="utf-8")
        pin = ["--source-commit", source] if source is not None else []
        return subprocess.run([sys.executable, str(CLI), "--root", str(self.root), *pin],
                              text=True, capture_output=True, check=False)

    def plan(self, source=None):
        result = self.invoke(source=source)
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def refused(self):
        result = self.invoke()
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(result.stdout, "")

    def test_empty_is_explicitly_skipped(self):
        plan = self.plan()
        self.assertEqual(plan["live_checks_run"], 0)
        self.assertEqual(len(plan["cases"]), 8)
        self.assertTrue(all(x["status"] == "skip-missing-prerequisites" for x in plan["cases"].values()))

    def test_complete_is_staged_not_pass(self):
        add_host_assets(self.root, self.spec["inputs"])
        for role in ("windows_boot", "windows_setup", "windows_update", "linux_boot", "linux_guest_tool"):
            self.artifact(role)
        for role in ("windows_vm", "linux_vm"):
            self.spec["inputs"][role] = f"HCSBoxAcceptance-{self.lab}-{role}"
        for role in ("networkd_lab", "vss_test_volume", "gpu_pv_lab", "gpu_dda_lab",
                     "dual_host_lab", "checkpoint_storage_lab", "host_install_lab"):
            self.spec["inputs"][role] = f"lab-{self.lab}-{role}".replace("_", "-")
        plan = self.plan(self.spec["source_commit"])
        self.assertEqual(plan["live_checks_run"], 0)
        self.assertTrue(plan["independent_source_pin_verified"])
        self.assertTrue(all(x["status"] == "staged-not-run" for x in plan["cases"].values()))
        self.assertEqual(len(plan["verified_hash_inputs"]), 9)
        self.assertEqual(plan["verified_host_packages"]["host_update_package"]["binary_sha256"],
                         self.spec["inputs"]["host_binary"]["sha256"])

    def test_host_case_needs_independent_source_and_reservation(self):
        add_host_assets(self.root, self.spec["inputs"])
        self.spec["inputs"]["windows_vm"] = f"HCSBoxAcceptance-{self.lab}-windows_vm"
        self.assertEqual(set(self.plan()["cases"][HOST_CASE]["missing"]),
                         {"host_install_lab", "independent_source_pin"})
        self.spec["inputs"]["host_install_lab"] = f"lab-{self.lab}-dedicated-windows"
        self.assertEqual(self.plan(self.spec["source_commit"])["cases"][HOST_CASE]["status"], "staged-not-run")
        self.assertEqual(self.invoke(source="12" * 20).returncode, 2)

    def test_update_archive_must_match_pinned_binary_and_script(self):
        for role, content, name in (("host_binary", fake_pe("unrelated"), "NanaBox.exe"),
                                    ("host_installer", b"other script", "InstallHCSBox.ps1")):
            with self.subTest(role=role):
                add_host_assets(self.root, self.spec["inputs"])
                add_asset(self.root, self.spec["inputs"], role, content, name)
                self.refused()

    def test_package_members_not_just_outer_hash(self):
        for data in (b"not a zip", package(fake_pe("arm", 0xaa64)), package(fake_pe("ok"), corrupt=True),
                     package(fake_pe("ok"), extra="../other"), package(fake_pe("ok"), extra="unlisted.dll"),
                     package(fake_pe("ok"), extra="NANABOX.EXE")):
            with self.subTest(size=len(data)):
                add_host_assets(self.root, self.spec["inputs"])
                add_asset(self.root, self.spec["inputs"], "host_previous_package", data, "previous.zip")
                self.refused()

    def test_two_names_for_same_build_are_not_an_upgrade(self):
        add_host_assets(self.root, self.spec["inputs"])
        duplicate = package(fake_pe("candidate host"), embedded=None)
        add_asset(self.root, self.spec["inputs"], "host_previous_package", duplicate, "previous.zip")
        self.refused()

    def test_checkpoint_requires_dedicated_storage_reservation(self):
        for role in ("host_binary", "windows_boot"):
            self.artifact(role)
        self.spec["inputs"]["windows_vm"] = f"HCSBoxAcceptance-{self.lab}-windows_vm"
        checkpoint = self.plan()["cases"]["stopped-checkpoint-recovery"]
        self.assertEqual(checkpoint["status"], "skip-missing-prerequisites")
        self.spec["inputs"]["checkpoint_storage_lab"] = f"lab-{self.lab}-checkpoint-storage"
        unpinned = self.plan()
        self.assertFalse(unpinned["independent_source_pin_verified"])
        self.assertTrue(all(row["status"] != "staged-not-run" and "independent_source_pin" in row["missing"]
                            for row in unpinned["cases"].values()))
        pinned = self.plan(self.spec["source_commit"])
        self.assertTrue(pinned["independent_source_pin_verified"])
        self.assertEqual(pinned["cases"]["stopped-checkpoint-recovery"]["status"], "staged-not-run")

    def test_vm_is_not_arbitrary(self):
        self.spec["inputs"]["windows_vm"] = "production"
        self.refused()

    def test_reservation_is_not_device_selector(self):
        self.spec["inputs"]["gpu_pv_lab"] = "PCIROOT"
        self.refused()

    def test_commit_must_be_pinned(self):
        self.spec["source_commit"] = "abcd123"
        self.refused()

    def test_traversal_ads_and_dos_alias_refused(self):
        self.artifact("host_binary")
        for path in ["inputs/../artifact", "inputs/test:stream", "inputs/CON.txt", "/inputs/file", "inputs/test."]:
            with self.subTest(path=path):
                self.spec["inputs"]["host_binary"]["path"] = path
                self.refused()

    def test_empty_installer_is_not_staged_even_with_exact_hash(self):
        for role in ("windows_setup", "windows_update", "linux_guest_tool"):
            with self.subTest(role=role):
                self.artifact(role, b"")
                result = self.invoke()
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")
                self.assertIn(f"{role}: installer artifact is empty", result.stderr)
                self.assertNotIn(str(self.root), result.stderr)
                del self.spec["inputs"][role]

    def test_modified_artifact_refused(self):
        self.artifact("host_binary").write_bytes(b"modified")
        self.refused()

    def test_duplicate_keys_refused(self):
        self.assertEqual(self.invoke('{"lab_id":1,"lab_id":2}').returncode, 2)

    def test_bool_schema_refused(self):
        self.spec["schema"] = True
        self.refused()

    def test_hard_link_refused(self):
        path = self.artifact("host_binary")
        import os
        try:
            os.link(path, self.root / "alias")
        except OSError as exc:
            self.skipTest(str(exc))
        self.refused()

    def test_symbolic_link_refused(self):
        path = self.artifact("host_binary")
        target = self.root / "destination"
        path.rename(target)
        try:
            path.symlink_to(target)
        except OSError as exc:
            self.skipTest(str(exc))
        self.refused()

    def test_equal_upgrade_payloads_refused(self):
        self.artifact("windows_setup", b"same")
        self.artifact("windows_update", b"same")
        self.refused()


if __name__ == "__main__":
    unittest.main()
