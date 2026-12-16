"""Check generated fallback DVD cleanup without launching Windows or PowerShell."""
import pathlib
import re

source = (pathlib.Path(__file__).resolve().parents[1] / "NanaBox" / "GuestToolMedia.h").read_text(
    encoding="utf-8-sig")
body = re.search(r'addText\(L"setup\.ps1", R"ps\((.*?)\)ps"\);', source, re.S).group(1)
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
assert "exit $p.ExitCode" in source and "Installation failed or cancelled." in source
print("PASS: generated DVD fallback preserves setup outcome across staging cleanup failures")
