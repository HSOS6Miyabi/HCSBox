#!/usr/bin/env python3
"""Exercise only the embedded Linux worker's installed-settings translator."""
import json
from pathlib import Path
import re
import tempfile
import unittest

root = Path(__file__).resolve().parents[1]
source = (root / 'GuestTool/GuestPackageLinux.h').read_text()
translate = re.search(r"^def install_options\(.*?(?=^bundle_unit)", source, re.S | re.M)[0]
known = {"Version": 1, "Core": {"Enabled": True}, "Network": {}, "Filesystem": {}, "Plan9": {}}


class PreserveOptions(unittest.TestCase):
    def run_config(self, settings):
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory)
            raw = settings if isinstance(settings, str) else json.dumps(settings)
            file = config / "services.json"
            file.write_text(raw)
            def require(valid):
                if not valid:
                    raise ValueError("Invalid guest package or installation")
            scope = dict(json=json, config=config, trusted=lambda path: path, require=require)
            exec(translate, scope)
            try:
                return scope["install_options"]()
            finally:
                self.assertEqual(file.read_text(), raw)

    def test_historical_missing_false_settings(self):
        self.assertEqual(self.run_config(known), ["--backend", "systemd"])

    def test_known_options_round_trip_to_exact_switches(self):
        settings = dict(known, Core={key: True for key in ("Enabled", "FileExchange", "AllowClockSet",
            "CheckpointQuiesce", "AllowShutdown", "AllowGpuManagement", "AllowCacheReclaim")},
            Network={"Enabled": True}, Filesystem={"Enabled": True, "AllowWrite": True}, Plan9={"Enabled": True})
        self.assertEqual(self.run_config(settings), ["--backend", "systemd", "--enable-file-exchange",
            "--allow-clock-set", "--allow-checkpoint-quiesce", "--allow-shutdown", "--allow-gpu-management",
            "--allow-cache-reclaim", "--enable-network", "--enable-guest-filesystem",
            "--allow-guest-filesystem-write", "--enable-plan9"])

    def test_unrepresentable_or_inconsistent_settings_fail(self):
        for changed in ({"FutureSection": {}}, {"Core": {"Enabled": True, "FuturePermission": True}},
                        {"Filesystem": {"AllowWrite": True}}, {"Network": {"Enabled": 1}},
                        {"Version": True}, {"Plan9": []}, {"Core": {"Enabled": False}}):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                self.run_config(dict(known, **changed))

    def test_duplicate_key_fails(self):
        raw = '{"Version":1,"Core":{"Enabled":true},"Network":{"Enabled":true,"Enabled":false},"Filesystem":{},"Plan9":{}}'
        with self.assertRaisesRegex(ValueError, 'Duplicate'):
            self.run_config(raw)


if __name__ == "__main__":
    unittest.main()
