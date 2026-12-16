#!/usr/bin/env python3
"""Source contracts only; never invoke PowerShell, SCM, or a Windows guest."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[1] / "GuestTool" /
          "UninstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")


class UninstallOwnership(unittest.TestCase):
    def test_preflight_before_any_mutation(self):
        preflight = SOURCE.split("$filesystem = Get-Service", 1)[0]
        self.assertIn("$ownedNetwork = Get-OwnedNativeGuestService", preflight)
        self.assertIn("$ownedCore = Get-OwnedNativeGuestService", preflight)
        self.assertIn("Get-CimInstance Win32_Service", preflight)
        self.assertIn("-ErrorAction Stop", preflight)
        self.assertIn("[string]::Equals($registration.PathName, $expected", preflight)
        self.assertNotIn("StartsWith", preflight)
        self.assertEqual(preflight.count("[IO.FileAttributes]::ReparsePoint"), 2)
        self.assertIn("permits untrusted modification", preflight)
        for effect in ("Stop-Service", "sc.exe delete", "Remove-Item"):
            self.assertNotIn(effect, preflight)

    def test_supported_cli_commands_match_finite_whitelist(self):
        installer = (Path(__file__).resolve().parents[1] / "GuestTool" /
                     "InstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")
        import itertools
        import re
        accepted_suffixes = re.findall(r"'( --[^']+)'", SOURCE.split("foreach ($suffix in @(", 1)[1]
                                       .split(")) {", 1)[0])
        cli_suffixes = re.findall(r"\$nativeArgs \+= '( --[^']+)'", installer)
        self.assertEqual(accepted_suffixes, cli_suffixes)
        self.assertEqual(len(accepted_suffixes), 4)
        self.assertIn("GetFolderPath('CommonApplicationData')", SOURCE)
        self.assertIn("Join-Path $env:ProgramData 'NanaBox Guest Exchange'", installer)
        self.assertIn("$coreCommands += @($coreCommands | ForEach-Object { $_ + $suffix })", SOURCE)
        commands = {" --service" + "".join(s for s, include in zip(cli_suffixes, mask) if include)
                    for mask in itertools.product((False, True), repeat=len(cli_suffixes))}
        self.assertEqual(len(commands), 16)
        self.assertIn(" --service", commands)
        self.assertIn(" --service --allow-unicode-input", commands)
        self.assertNotIn(" --service --allow-unicode-input --allow-clock-set", commands)
        self.assertNotIn(" --service --foreign", commands)
        self.assertIn("($nativeCommand + ' --network --dns-tunnel')", SOURCE)
        self.assertIn("$networkImage += ' --dns-tunnel'", installer)

    def test_partial_pair_is_handled_independently(self):
        self.assertIn("if ($ownedNetwork) { Remove-OwnedNativeGuestService", SOURCE)
        self.assertIn("if ($ownedCore) { Remove-OwnedNativeGuestService", SOURCE)
        self.assertIn("if ($null -eq $registration) { return }", SOURCE)
        self.assertNotIn("$ownedNetwork -and $ownedCore", SOURCE)

    def test_service_and_payload_readbacks_precede_removal(self):
        action = SOURCE.split("function Remove-OwnedNativeGuestService", 1)[1]
        checked = "Get-OwnedNativeGuestService $Name $ExpectedCommands"
        progress = [-1]
        for step in (checked, "Stop-Service -Name $Name -ErrorAction Stop", "WaitForStatus('Stopped'",
                     "$service.Refresh()", "$service.Dispose()", checked, "sc.exe delete $Name"):
            progress.append(action.index(step, progress[-1] + 1))
        payload = action.split("if (Test-Path -LiteralPath $nativeDir) {", 1)[1]
        self.assertLess(payload.index("payload has been retained"),
                        payload.index("Remove-Item -LiteralPath $nativeFile"))


if __name__ == "__main__":
    unittest.main()
