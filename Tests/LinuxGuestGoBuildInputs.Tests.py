"""Check the real builder command's input policy with a synthetic local go."""
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

source = (Path(__file__).resolve().parents[1] / "GuestTool" /
          "BuildLinuxGuestPackage.sh").read_text()
step = re.search(r'(?m)^\(\n    cd FilesystemServer\n[\s\S]*?^\)$', source).group()
with TemporaryDirectory() as scratch:
    root = Path(scratch)
    (root / "FilesystemServer").mkdir()
    probe = root / "go"
    probe.write_text("#!/bin/sh\n" +
                     "printf '%s\\n' \"$PWD\" \"$GOWORK\" \"$GOTOOLCHAIN\" \"$GOFLAGS\" \"$GOARCH\" \"$@\"\n")
    probe.chmod(0o700)
    for architecture in ("amd64", "arm64"):
        result = subprocess.check_output(
            ["/bin/sh", "-c", step], cwd=root,
            env={**os.environ, "PATH": str(root) + ":" + os.environ["PATH"],
                 "architecture": architecture, "output": str(root / "out"),
                 "GOWORK": str(root / "foreign.go.work"), "GOTOOLCHAIN": "auto", "GOFLAGS": "-modfile=foreign.mod"},
            text=True).splitlines()
        assert result[:6] == [str(root / "FilesystemServer"), "off", "local", " ", architecture, "build"], result
        assert "-mod=readonly" in result and result[-1] == ".", result
print("PASS: Go release build selects the exact module for both target architectures")
