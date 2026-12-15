from datetime import datetime, timezone
import json
from pathlib import Path
import subprocess
import tempfile
import sys
import unittest
import uuid

sys.dont_write_bytecode = True
from NativeRoadmapCoverage import CHECKPOINTS, evaluate

NOW = datetime.now(timezone.utc).replace(microsecond=0)


def case(key, architecture=None, run=None):
    context = {"run_id": run or str(uuid.uuid4()), "measured_at": NOW.strftime("%Y-%m-%dT%H:%M:%SZ")}
    if architecture:
        context["architecture"] = architecture
    return {"context": context, "checkpoints": {n: {"observed": True, "readback": "synthetic"} for n in CHECKPOINTS[key]}}


class Roadmap(unittest.TestCase):
    def check(self, entries):
        return evaluate(entries, NOW, NOW)

    def test_single_architecture_not_both(self):
        row = self.check({"windows-x64": case("windows-x64", "x64")})
        self.assertEqual(row["windows-arm64"], "NOT_RUN")
        with self.assertRaises(ValueError):
            self.check({"windows-arm64": case("windows-arm64", "x64")})

    def test_same_run_id_refused(self):
        run = str(uuid.uuid4())
        with self.assertRaises(ValueError):
            self.check({k: case(k, a, run) for k, a in [("windows-x64", "x64"), ("windows-arm64", "arm64")]})

    def test_no_attempt_not_live(self):
        row = self.check({"migration-offline": case("migration-offline"),
                          "migration-live": {"reason": "not-supported"}})
        self.assertEqual(row["migration-offline"], "RECORDED")
        self.assertEqual(row["migration-live"], "BLOCKED_NO_ATTEMPT")

    def test_case_skip_and_checkpoint_skip_cannot_pass(self):
        self.assertEqual(self.check({"serial": {"reason": "approval-missing"}})["serial"], "BLOCKED")
        row = case("serial")
        row["checkpoints"]["adoption"] = {"status": "SKIPPED"}
        with self.assertRaises(ValueError):
            self.check({"serial": row})

    def test_cli_missing_roadmap_cannot_green(self):
        with tempfile.TemporaryDirectory() as tmp:
            lab = uuid.uuid4().hex
            root = Path(tmp).resolve() / ("HCSBox-Acceptance-" + lab)
            root.mkdir()
            commit = "bc" * 20
            (root / "acceptance.json").write_text(json.dumps(
                {"schema": 1, "lab_id": lab, "source_commit": commit, "inputs": {}}))
            cli = Path(__file__).with_name("NativeRoadmapCoverage.py")
            result = subprocess.run([sys.executable, str(cli), "--root", str(root),
                                     "--source-commit", commit], text=True, capture_output=True)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertFalse(json.loads(result.stdout)["complete"])

    def test_negative_checkpoint(self):
        row = case("serial")
        row["checkpoints"]["adoption"]["observed"] = False
        self.assertEqual(self.check({"serial": row})["serial"], "FAIL")


if __name__ == "__main__":
    unittest.main()
