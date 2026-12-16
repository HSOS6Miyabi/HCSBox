#!/usr/bin/env python3
"""Synthetic CLI fixtures; no host or guest operations."""
from datetime import datetime, timezone, timedelta
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid

sys.dont_write_bytecode = True
from NativeAcceptanceHostFixtures import add_host_assets, mock_worker_captures
from NativeAcceptancePreflight import FILES, HOST_CASE, HOST_PACKAGES, VMS, RESERVATIONS
from NativeAcceptanceResult import ASSERTIONS, WORKER_CONTINUITY

CLI = Path(__file__).with_name("NativeAcceptanceReadiness.py")


def put(path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = json.dumps(obj).encode("utf-8")
    path.write_bytes(raw)
    return hashlib.sha256(raw).hexdigest()


class Readiness(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        lab = uuid.uuid4().hex
        self.root = Path(scratch.name).resolve() / ("HCSBox-Acceptance-" + lab)
        self.root.mkdir()
        inputs = self.root / "inputs"
        inputs.mkdir()
        assets = {}
        for name in FILES - HOST_PACKAGES - {"host_installer"}:
            data = name.encode("ascii")
            (inputs / name).write_bytes(data)
            assets[name] = {"path": "inputs/" + name, "sha256": hashlib.sha256(data).hexdigest()}
        add_host_assets(self.root, assets)
        for name in VMS:
            assets[name] = f"HCSBoxAcceptance-{lab}-{name}"
        for name in RESERVATIONS:
            assets[name] = f"lab-{lab}-{name.replace('_', '-')}"
        self.assets = assets
        self.binding = {"schema": 1, "source_commit": "bc" * 20, "lab_id": lab}
        self.binding["manifest_sha256"] = put(self.root / "acceptance.json", dict(self.binding, inputs=assets))
        self.at = (datetime.now(timezone.utc) - timedelta(seconds=2)).strftime("%Y-%m-%dT%H:%M:%SZ")
        self.receipt = dict(self.binding, operator="fixture", recorded_at=self.at, cases={})

    def measure(self, case, failure=None):
        values = {}
        for key in ASSERTIONS[case]:
            child = self.root / "evidence" / case / (key + ".json")
            evidence = dict(self.binding, case=case, assertion=key,
                            observed=key != failure, measured_at=self.at, measurement="Synthetic")
            if case == HOST_CASE and key == WORKER_CONTINUITY:
                evidence["worker_status_sha256"] = mock_worker_captures(self.root, self.binding, self.at)
            values[key] = put(child, evidence)
        self.receipt["cases"][case] = {"assertions": values}

    def check(self, code, *, save=True):
        if save:
            put(self.root / "acceptance-result.json", self.receipt)
        answer = subprocess.run([sys.executable, str(CLI), "--root", str(self.root),
                                 "--source-commit", self.binding["source_commit"]],
                                capture_output=True, text=True, check=False)
        self.assertEqual(answer.returncode, code, answer.stderr)
        return json.loads(answer.stdout) if code != 2 else answer.stderr

    def test_no_receipt_fails_completeness(self):
        self.assertEqual(set(self.check(1, save=False)["blocking_cases"].values()), {"NOT_RUN"})

    def test_old_manifest_and_receipt_without_host_case_stays_incomplete(self):
        for key in HOST_PACKAGES | {"host_installer", "host_install_lab"}:
            self.assets.pop(key)
        spec = {k: v for k, v in self.binding.items() if k != "manifest_sha256"}
        self.binding["manifest_sha256"] = put(self.root / "acceptance.json", dict(spec, inputs=self.assets))
        self.receipt["manifest_sha256"] = self.binding["manifest_sha256"]
        for case in ASSERTIONS.keys() - {HOST_CASE}:
            self.measure(case)
        self.assertEqual(self.check(1)["blocking_cases"], {HOST_CASE: "NOT_RUN"})

    def test_pack_without_checkpoint_is_not_release_ready(self):
        checkpoint = "stopped-checkpoint-recovery"
        for case in ASSERTIONS.keys() - {checkpoint}:
            self.measure(case)
        self.assertEqual(self.check(1)["blocking_cases"], {checkpoint: "NOT_RUN"})
        self.measure(checkpoint, "abandoned-preparation-original-bytes-preserved")
        self.assertIn(checkpoint, self.check(1)["blocking_cases"])
        self.measure(checkpoint)
        report = self.check(0)
        self.assertFalse(report["native_acceptance_proven"])
        self.assertFalse(report["release_authorized"])

    def test_one_case_does_not_green_batch(self):
        case = next(iter(ASSERTIONS))
        self.measure(case)
        self.assertEqual(set(self.check(1)["blocking_cases"]), set(ASSERTIONS) - {case})

    def test_skip_and_negative_both_block(self):
        a, b = list(ASSERTIONS)[:2]
        self.receipt["cases"][a] = {"skip_reason": "unsafe-to-proceed"}
        self.measure(b, ASSERTIONS[b][0])
        self.assertEqual(self.check(1)["blocking_cases"][a], "SKIPPED")
        self.assertEqual(self.check(1)["blocking_cases"][b], "FAIL")

    def test_all_complete_cannot_authorize_or_prove_live(self):
        for case in ASSERTIONS:
            self.measure(case)
        status = self.check(0)
        self.assertEqual(status["status"], "COMPLETE_UNAUTHENTICATED_RECORD")
        self.assertFalse(status["release_authorized"])
        self.assertFalse(status["native_acceptance_proven"])

    def test_prebuilt_summary_cannot_spoof_batch(self):
        self.receipt["cases"] = {case: {"status": "QUALIFIED"} for case in ASSERTIONS}
        self.check(2)

    def test_digest_mismatch_cannot_be_incomplete_or_green(self):
        self.receipt["manifest_sha256"] = "a0" * 32
        self.check(2)


if __name__ == "__main__":
    unittest.main()
