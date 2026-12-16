"""Exercise only the Linux bundle builder's dependency preflight."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

checkout = Path(__file__).resolve().parents[1] / "GuestTool"
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    tool = root / "GuestTool"
    (tool / "FilesystemServer").mkdir(parents=True)
    shutil.copyfile(checkout / "BuildLinuxGuestPackage.sh", tool / "build.sh")
    shutil.copyfile(checkout / "FilesystemServer" / "go.mod", tool / "FilesystemServer" / "go.mod")
    bin_dir = root / "bin"
    bin_dir.mkdir()
    for name, body in {
        "go": 'test "$GOTOOLCHAIN" = local && test "$GO111MODULE" = off && test "$GOWORK" = off && test "$GOENV" = off && test "$*" = "env GOVERSION" || exit 70\n'
              'test "$FAKE_GO" != absent || exit 71\nprintf "%s\\n" "$FAKE_GO"\n',
        "g++": 'printf called > "$TEST_MARKER"\nexit 19\n',
    }.items():
        path = bin_dir / name
        path.write_text("#!/bin/sh\n" + body)
        path.chmod(0o700)
    marker = root / "cxx-called"
    output = root / "output"
    unrelated = root / "caller"
    unrelated.mkdir()
    (unrelated / "go.work").write_text("go 1.99.0\n")
    environment = dict(os.environ, PATH=f"{bin_dir}:{os.environ['PATH']}", TEST_MARKER=str(marker),
                       GO111MODULE="on", GOWORK=str(unrelated / "go.work"), GOENV=str(unrelated / "go.env"))
    for version in ("absent", "unexpected tool", "go1.24.99", "go1.99rc1"):
        result = subprocess.run(["sh", tool / "build.sh", "--output", output],
                                env=dict(environment, FAKE_GO=version), cwd=unrelated, capture_output=True, text=True)
        assert result.returncode == 1 and "Go" in result.stderr, result
        assert not output.exists() and not marker.exists()
    import re
    minimum = re.search(r"^go (\S+)$", (checkout / "FilesystemServer" / "go.mod").read_text(), re.M)[1]
    result = subprocess.run(["sh", tool / "build.sh", "--output", output],
                            env=dict(environment, FAKE_GO="go" + minimum), cwd=unrelated, capture_output=True, text=True)
    assert result.returncode == 19 and marker.exists() and not output.exists(), result
print("Four invalid Go tools rejected before output, and valid minimum reaches existing C++ preflight")
