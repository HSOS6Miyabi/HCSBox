import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid

CLI = Path(__file__).with_name("NativeIntegrationEvidence.py")


class IntegrationEvidence(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cfg = Path(tmp.name) / "config.7b"
        self.rpt = self.cfg.with_suffix(".json")
        self.vm = {"Type": "VirtualMachine", "HcsGuestServices": {"Heartbeat": True, "Shutdown": False}}
        self.runtime = str(uuid.uuid4())
        self.report = {"Version": 1, "Success": True, "Resource": "heartbeat", "RuntimeId": self.runtime,
                       "RuntimeEpochVerified": True, "ReadOnlyGuestQuery": True,
                       "Data": {"NativeGuestTool": True, "Alive": True, "ProtocolVersion": 1, "ServiceUptimeSeconds": 0}}

    def run_cli(self, expected=0, with_report=True):
        self.cfg.write_text(json.dumps({"NanaBox": self.vm}))
        self.rpt.write_text(json.dumps(self.report))
        args = [sys.executable, str(CLI), "--config", str(self.cfg)]
        if with_report:
            args += ["--heartbeat-report", str(self.rpt), "--expected-runtime-id", self.runtime]
        p = subprocess.run(args, text=True, capture_output=True)
        self.assertEqual(p.returncode, expected, p.stderr)
        return json.loads(p.stdout) if expected == 0 else None

    def test_config_only_not_live(self):
        r = self.run_cli(with_report=False)
        self.assertEqual(r["guest_tool_heartbeat"], "NOT_QUERIED")
        self.assertEqual(r["native_hcs_services"]["Heartbeat"]["creation"], "DECLARED")
        self.assertEqual(r["native_hcs_services"]["Shutdown"]["creation"], "OMITTED")

    def test_agent_observation_never_native_state(self):
        r = self.run_cli()
        self.assertEqual(r["guest_tool_heartbeat"], "REPORTED_ALIVE")
        self.assertFalse(r["input_origin_authenticated"])
        self.assertTrue(all(v["operational_state"] == "NOT_QUERYABLE_BY_THIS_EVIDENCE"
                            for v in r["native_hcs_services"].values()))

    def test_missing_typed_options_not_inferred_as_disabled(self):
        self.vm.pop("HcsGuestServices")
        r = self.run_cli(with_report=False)
        self.assertTrue(all(v["creation"] == "UNSPECIFIED" for v in r["native_hcs_services"].values()))

    def test_invalid_kvp_options(self):
        self.vm["HcsGuestServices"]["KvpSettings"] = {"EntriesToBeAdded": {"label": 77}}
        self.run_cli(2, with_report=False)

    def test_wrong_epoch(self):
        self.report["RuntimeId"] = str(uuid.uuid4())
        self.run_cli(2)

    def test_wrong_resource(self):
        self.report["Resource"] = "system"
        self.run_cli(2)

    def test_nonboolean_epoch_claim(self):
        self.report["RuntimeEpochVerified"] = 1
        self.run_cli(2)

    def test_nonboolean_creation_claim(self):
        self.vm["HcsGuestServices"]["Heartbeat"] = "true"
        self.run_cli(2)


if __name__ == "__main__":
    unittest.main()
