#!/usr/bin/env python3
"""Synthetic file tests; no live acceptance and no privilege."""
import datetime as dt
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
from NativeAcceptancePreflight import HOST_CASE
from NativeAcceptanceResult import ASSERTIONS, WORKER_CONTINUITY

CLI = Path(__file__).with_name("NativeAcceptanceResult.py")
SOURCE = "ab" * 20
CASE = "gpu-pv"


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = json.dumps(value).encode()
    path.write_bytes(raw)
    return hashlib.sha256(raw).hexdigest()


class ResultTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.lab = uuid.uuid4().hex
        self.root = Path(folder.name).resolve() / ("HCSBox-Acceptance-" + self.lab)
        assets = {}
        for role in ("host_binary", "windows_boot"):
            name = "inputs/" + role
            file = self.root / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(role.encode())
            assets[role] = {"path": name, "sha256": hashlib.sha256(role.encode()).hexdigest()}
        assets["windows_vm"] = f"HCSBoxAcceptance-{self.lab}-windows_vm"
        assets["gpu_pv_lab"] = f"lab-{self.lab}-dedicated-gpu"
        self.spec = {"schema": 1, "lab_id": self.lab, "source_commit": SOURCE, "inputs": assets}
        self.binding = {k: self.spec[k] for k in ("schema", "lab_id", "source_commit")}
        self.binding["manifest_sha256"] = write(self.root / "acceptance.json", self.spec)
        self.time = dt.datetime.now(dt.timezone.utc) - dt.timedelta(seconds=2)
        self.stamp = self.time.strftime("%Y-%m-%dT%H:%M:%SZ")
        self.record = dict(self.binding, operator="fixture-operator", recorded_at=self.stamp, cases={})

    def invoke(self, source=SOURCE):
        return subprocess.run([sys.executable, str(CLI), "--root", str(self.root),
                               "--source-commit", source], capture_output=True, text=True, check=False)

    def result(self, *, code=0):
        write(self.root / "acceptance-result.json", self.record)
        p = self.invoke()
        self.assertEqual(p.returncode, code, p.stderr)
        return json.loads(p.stdout) if code == 0 else p.stderr

    def observation(self, name, observed=True, **changes):
        path = self.root / "evidence" / CASE / (name + ".json")
        fields = dict(self.binding, case=CASE, assertion=name, observed=observed,
                      measured_at=self.stamp, measurement="Synthetic low-level fixture observation")
        fields.update(changes)
        return write(path, fields)

    def measure(self):
        self.record["cases"][CASE] = {"assertions": {
            key: self.observation(key) for key in ASSERTIONS[CASE]}}
        return self.record["cases"][CASE]["assertions"]

    def measure_host(self, *, tweak_before=None, tweak_after=None):
        assets = self.spec["inputs"]
        add_host_assets(self.root, assets)
        assets["host_install_lab"] = f"lab-{self.lab}-dedicated-windows"
        self.binding["manifest_sha256"] = write(self.root / "acceptance.json", self.spec)
        self.record["manifest_sha256"] = self.binding["manifest_sha256"]
        case_dir = self.root / "evidence" / HOST_CASE
        hashes = mock_worker_captures(self.root, self.binding, self.stamp,
                                      tweak_before=tweak_before, tweak_after=tweak_after)
        observations = {}
        for name in ASSERTIONS[HOST_CASE]:
            value = dict(self.binding, case=HOST_CASE, assertion=name, observed=True,
                         measured_at=self.stamp, measurement="Synthetic acceptance only")
            if name == WORKER_CONTINUITY:
                value["worker_status_sha256"] = hashes
            observations[name] = write(case_dir / (name + ".json"), value)
        self.record["cases"][HOST_CASE] = {"assertions": observations}
        return case_dir

    def test_host_case_needs_paired_native_identity_readback(self):
        self.measure_host()
        self.assertEqual(self.result()["cases"][HOST_CASE]["status"], "QUALIFIED")

    def test_host_recycled_pid_or_generation_does_not_qualify(self):
        for field, value in (("ProcessId", 1235), ("ProcessCreationTime", 134089200000000002),
                             ("Generation", 2), ("RuntimeId", str(uuid.uuid4())), ("State", "Stopped")):
            with self.subTest(field=field):
                self.measure_host(tweak_after=lambda capture: capture["response"].update({field: value}))
                case = self.result()["cases"][HOST_CASE]
                self.assertEqual(case["status"], "FAIL")
                self.assertEqual(case["failed_assertions"], [WORKER_CONTINUITY])

    def test_changed_or_unbound_worker_capture_rejected(self):
        case = self.measure_host()
        capture = case / "worker-after.json"
        capture.write_bytes(capture.read_bytes() + b" ")
        self.result(code=2)
        self.measure_host(tweak_after=lambda value: value.update(lab_id=uuid.uuid4().hex))
        self.result(code=2)

    def test_same_time_wrong_vm_and_invalid_pid_rejected(self):
        for tweak in (lambda cap: cap.update(captured_at=(self.time - dt.timedelta(seconds=2)).strftime("%Y-%m-%dT%H:%M:%SZ")),
                      lambda cap: cap["response"].update(Name="different-VM"),
                      lambda cap: cap["response"].update(ProcessId=True)):
            with self.subTest(tweak=tweak):
                self.measure_host(tweak_after=tweak)
                self.result(code=2)

    def test_missing_receipt_all_not_run(self):
        result = self.invoke()
        self.assertEqual(result.returncode, 0, result.stderr)
        data = json.loads(result.stdout)
        self.assertTrue(all(c["status"] == "NOT_RUN" for c in data["cases"].values()))
        self.assertEqual(data["live_checks_run"], 0)

    def test_qualified_scope_and_skip_are_not_live_proof(self):
        self.measure()
        self.record["cases"]["windows-vss"] = {"skip_reason": "missing-prerequisites"}
        data = self.result()
        self.assertEqual(data["cases"][CASE]["status"], "QUALIFIED")
        self.assertEqual(data["cases"]["windows-vss"]["status"], "SKIPPED")
        self.assertFalse(data["operator_authenticated"])
        self.assertEqual(data["live_checks_run"], 0)

    def test_negative_measurement_derives_failure(self):
        measurements = self.measure()
        item = ASSERTIONS[CASE][0]
        measurements[item] = self.observation(item, False)
        self.assertEqual(self.result()["cases"][CASE],
                         {"status": "FAIL", "failed_assertions": [item], "measured_assertions": 4})

    def test_forged_status_rejected(self):
        self.record["cases"][CASE] = {"status": "QUALIFIED"}
        self.result(code=2)

    def test_wrong_lab_source_and_manifest_rejected(self):
        for key, value in [("lab_id", uuid.uuid4().hex), ("source_commit", "cc" * 20),
                           ("manifest_sha256", "cc" * 32)]:
            with self.subTest(key=key):
                self.record[key] = value
                self.result(code=2)
                self.record[key] = self.binding[key]
        self.assertEqual(self.invoke("cc" * 20).returncode, 2)

    def test_stale_and_future_rejected(self):
        for delta in (-8, 1):
            with self.subTest(delta=delta):
                self.record["recorded_at"] = (self.time + dt.timedelta(days=delta)).strftime("%Y-%m-%dT%H:%M:%SZ")
                self.result(code=2)

    def test_missing_observation_rejected(self):
        self.measure()
        (self.root / "evidence" / CASE / (ASSERTIONS[CASE][0] + ".json")).unlink()
        self.result(code=2)

    def test_partial_and_unknown_assertion_rejected(self):
        values = self.measure()
        values["unknown-device"] = values.pop(ASSERTIONS[CASE][0])
        self.result(code=2)

    def test_unknown_device_field_in_observation_rejected(self):
        values = self.measure()
        item = ASSERTIONS[CASE][0]
        values[item] = self.observation(item, device="not-a-reservation")
        self.result(code=2)

    def test_non_boolean_and_misbound_observation_rejected(self):
        values = self.measure()
        item = ASSERTIONS[CASE][0]
        values[item] = self.observation(item, "QUALIFIED")
        self.result(code=2)
        values[item] = self.observation(item, assertion="different")
        self.result(code=2)

    def test_contradictory_skip_rejected(self):
        self.record["cases"][CASE] = {"skip_reason": "missing-prerequisites"}
        self.result(code=2)
        self.record["cases"][CASE] = {"skip_reason": "lab-unavailable", "assertions": {}}
        self.result(code=2)

    def test_post_record_observation_rejected(self):
        values = self.measure()
        item = ASSERTIONS[CASE][0]
        after = (self.time + dt.timedelta(seconds=1)).strftime("%Y-%m-%dT%H:%M:%SZ")
        values[item] = self.observation(item, measured_at=after)
        self.result(code=2)

    def test_measurement_requires_staged_prerequisites(self):
        values = self.measure()
        self.record["cases"]["gpu-dda"] = {"assertions": values}
        self.result(code=2)

    def test_symlinked_observation_rejected(self):
        self.measure()
        path = self.root / "evidence" / CASE / (ASSERTIONS[CASE][0] + ".json")
        target = path.with_suffix(".saved")
        path.rename(target)
        try:
            path.symlink_to(target)
        except OSError as exc:
            self.skipTest(str(exc))
        self.result(code=2)

    def test_changed_observation_digest_rejected(self):
        self.measure()
        self.observation(ASSERTIONS[CASE][0], False)
        self.result(code=2)


if __name__ == "__main__":
    unittest.main()
