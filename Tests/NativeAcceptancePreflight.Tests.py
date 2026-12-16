#!/usr/bin/env python3
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid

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
        content = content or role.encode()
        path = self.root / "inputs" / role
        path.write_bytes(content)
        self.spec["inputs"][role] = {"path": "inputs/" + role, "sha256": hashlib.sha256(content).hexdigest()}
        return path

    def invoke(self, raw=None):
        self.manifest.write_text(raw if raw is not None else json.dumps(self.spec), encoding="utf-8")
        return subprocess.run([sys.executable, str(CLI), "--root", str(self.root)],
                              text=True, capture_output=True, check=False)

    def plan(self):
        result = self.invoke()
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def refused(self):
        result = self.invoke()
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(result.stdout, "")

    def test_empty_is_explicitly_skipped(self):
        plan = self.plan()
        self.assertEqual(plan["live_checks_run"], 0)
        self.assertEqual(len(plan["cases"]), 7)
        self.assertTrue(all(x["status"] == "skip-missing-prerequisites" for x in plan["cases"].values()))

    def test_complete_is_staged_not_pass(self):
        for role in ("host_binary", "windows_boot", "windows_setup", "windows_update", "linux_boot",
                     "linux_guest_tool"):
            self.artifact(role)
        for role in ("windows_vm", "linux_vm"):
            self.spec["inputs"][role] = f"HCSBoxAcceptance-{self.lab}-{role}"
        for role in ("networkd_lab", "vss_test_volume", "gpu_pv_lab", "gpu_dda_lab", "dual_host_lab", "checkpoint_storage_lab"):
            self.spec["inputs"][role] = f"lab-{self.lab}-{role}".replace("_", "-")
        plan = self.plan()
        self.assertEqual(plan["live_checks_run"], 0)
        self.assertTrue(all(x["status"] == "staged-not-run" for x in plan["cases"].values()))
        self.assertEqual(len(plan["verified_hash_inputs"]), 6)

    def test_checkpoint_requires_dedicated_storage_reservation(self):
        for role in ("host_binary", "windows_boot"):
            self.artifact(role)
        self.spec["inputs"]["windows_vm"] = f"HCSBoxAcceptance-{self.lab}-windows_vm"
        checkpoint = self.plan()["cases"]["stopped-checkpoint-recovery"]
        self.assertEqual(checkpoint["status"], "skip-missing-prerequisites")
        self.spec["inputs"]["checkpoint_storage_lab"] = f"lab-{self.lab}-checkpoint-storage"
        self.assertEqual(self.plan()["cases"]["stopped-checkpoint-recovery"]["status"], "staged-not-run")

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
