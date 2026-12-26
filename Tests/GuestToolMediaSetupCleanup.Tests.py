"""Check generated fallback DVD cleanup without launching Windows or PowerShell."""
import pathlib
import re

source = (pathlib.Path(__file__).resolve().parents[1] / "NanaBox" / "GuestToolMedia.h").read_text(
    encoding="utf-8-sig")
body = re.search(r'addText\(L"setup\.ps1", winrt::to_string\(std::wstring_view\(LR"ps\((.*?)\)ps"\)\)\);', source, re.S).group(1)
install, cleanup = body.split("} finally {", 1)
assert "$ErrorActionPreference = 'Stop'" in install
assert "catch" not in install, "The installer exception must propagate"
assert "& ($installer[0].FullName) -PreserveServiceArguments" in install
assert "& ($installer[0].FullName)" in install
assert re.search(r'try \{\s*Remove-Item -LiteralPath \$dir -Recurse -Force -ErrorAction Stop\s*\} catch \{', cleanup)
assert cleanup.count("Remove-Item") == 1, "Do not retry failed cleanup"
assert "Write-Warning -WarningAction Continue" in cleanup
assert "-f $dir, $_.Exception.Message" in cleanup
assert not re.search(r"\b(?:throw|exit|return)\b", cleanup)
batch = re.search(r'addText\(L"install\.cmd", R"cmd\((.*?)\)cmd"\);', source, re.S).group(1)
assert "setlocal EnableExtensions DisableDelayedExpansion" in batch
assert re.search(r'^set "ERRORLEVEL="\s*\n[^\n]*exit \$p\.ExitCode"\s*\nset "NanaBoxSetupExit=%ERRORLEVEL%"$', batch, re.M)
assert "if errorlevel" not in batch.lower()
exit_gate = re.search(
    r'^if not "%NanaBoxSetupExit%"=="(-?[0-9]+)" \(\n(.*?)^\)\n(.*?)\Z',
    batch, re.M | re.S
)
assert exit_gate is not None
okay, failure, success = exit_gate.groups()
assert okay == "0"
assert "Installation failed or cancelled. Setup exit code: %NanaBoxSetupExit%." in failure
assert "exit /b %NanaBoxSetupExit%" in failure and "Installation complete." not in failure
assert "Installation complete. This launcher does not verify service readiness." in success
assert success.rstrip().endswith("exit /b 0")
# Exercise the emitted equality policy, not Windows cmd.exe's parser or launcher.
for code in (-1073741819, -1, 1, 2, 3010):
    assert str(code) != okay and f"exit /b {code}" in failure.replace("%NanaBoxSetupExit%", str(code))
assert str(0) == okay

legacy = (pathlib.Path(__file__).resolve().parents[1] / "GuestTool" /
          "InstallWindowsGuest.ps1").read_text(encoding="utf-8-sig")
optional = legacy.rsplit("if ($EnableGuestFilesystem) {", 1)[1]
assert optional.index("InstallWindowsGuestFilesystem.ps1") < optional.index("setup completed.")
assert not legacy.rstrip().endswith("}") and "installed and started." not in legacy
print("PASS: DVD fallback cleanup and exact-zero completion routing; optional setup precedes final report")
