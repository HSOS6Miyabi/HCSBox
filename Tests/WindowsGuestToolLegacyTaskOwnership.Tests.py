#!/usr/bin/env python3
"""Static historical Task Scheduler contract; no task or Windows APIs run."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[1] / "GuestTool" /
          "UninstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")


class LegacyTaskOwnership(unittest.TestCase):
    def test_historical_root_and_single_action(self):
        # Historical producer ecf6121 installed a root SYSTEM startup task.
        before = SOURCE.split("$filesystem = Get-Service", 1)[0]
        for witness in ("$legacyTaskPath = '\\'", "$_.TaskPath -eq $legacyTaskPath",
                        "$_.TaskName -eq $legacyTaskName", "$actions.Count -ne 1",
                        "'S-1-5-18'", "LogonType -ne 'ServiceAccount'", "RunLevel -ne 'Highest'",
                        "$action.Arguments -cnotin $legacyArguments",
                        "$action.WorkingDirectory, $legacyDir",
                        "GetFolderPath('ProgramFilesX86')", "-I \"{0}\" serve",
                        " --exchange-root", " --allow-clock-set", " --dns-tunnel"):
            self.assertIn(witness, before)
        self.assertNotIn("Unregister-ScheduledTask", before)

    def test_mutation_is_bounded_to_reviewed_exact_task(self):
        body = SOURCE.split("if ($ownedLegacy) {\n    $task =", 1)[1]
        self.assertIn("Stop-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath", body)
        self.assertIn("Unregister-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath", body)
        self.assertIn("$task.State -notin @('Ready','Disabled')", body)
        self.assertLess(body.index("if (Get-OwnedLegacyGuestTask)"),
                        body.index("Remove-Item -LiteralPath $legacyScript"))
        self.assertIn("ReparsePoint", SOURCE.split("function Assert-LegacyGuestPayload", 1)[1]
                      .split("$ownedLegacy =", 1)[0])


if __name__ == "__main__":
    unittest.main()
