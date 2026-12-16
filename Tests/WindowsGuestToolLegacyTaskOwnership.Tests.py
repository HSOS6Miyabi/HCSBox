#!/usr/bin/env python3
"""Static historical Task Scheduler contract; no task or Windows APIs run."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[1] / "GuestTool" /
          "UninstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")


INSTALL = (Path(__file__).resolve().parents[1] / "GuestTool" /
           "InstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")


class LegacyTaskOwnership(unittest.TestCase):
    def test_install_and_uninstall_recognize_same_historical_task(self):
        def ownership(source):
            return source.split("function Get-OwnedLegacyGuestTask", 1)[1].split("return $task", 1)[0]
        self.assertEqual(ownership(INSTALL), ownership(SOURCE))
        self.assertIn("' --allow-clock-set', ' --dns-tunnel'", INSTALL)
        self.assertIn("$legacyArguments += @($legacyArguments | ForEach-Object { $_ + $suffix })", INSTALL)

    def test_migration_is_bounded_and_keeps_task_through_native_start(self):
        fresh = INSTALL.split("function Get-ReviewedLegacyGuestTask", 1)[1]
        admit = "$reviewedLegacy = Get-OwnedLegacyGuestTask"
        stop = "Stop-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath"
        retire = "Unregister-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath"
        order = (
            admit, "Initialize-ProtectedDirectory $nativeDir",
            "$task = Get-ReviewedLegacyGuestTask $reviewedLegacy", stop,
            "Start-Service -Name 'NanaBoxGuestNetwork'", "WaitForStatus('Running'",
            "Start-Service -Name 'NanaBoxGuestTool'", "WaitForStatus('Running'",
            "$task = Get-ReviewedLegacyGuestTask $reviewedLegacy", retire,
        )
        offset = -1
        for element in order:
            offset = fresh.index(element, offset + 1)
        self.assertIn("$before.Arguments -cne $after.Arguments", fresh)
        self.assertIn("$task.State -notin @('Ready','Disabled')", fresh)
        preserve = INSTALL.split("if ($PreserveServiceArguments) {", 1)[1].split(
            "$legacyTaskName =", 1)[0]
        self.assertNotIn("ScheduledTask", preserve)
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
