"""End-to-end destination-leaf policy on disposable Linux files only."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

TOOL = Path(__file__).resolve().parents[1] / "Tools"
STRICT = "--windows-destination-names"
assert os.geteuid() != 0, "run the ordinary-user fixture without root"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def run(tool, *args, input_bytes=None):
    return subprocess.run([sys.executable, "-B", str(TOOL / (tool + ".py")), *map(str, args)],
                          input=input_bytes, capture_output=True, timeout=8)


with tempfile.TemporaryDirectory() as temporary:
    parent = Path(temporary)
    source = parent / "export"
    source.mkdir()
    layout = {key: f"48707707-8f1b-4da1-84d9-{index:012}" for index, key in enumerate(
        ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"), 1)}
    items = []
    for filename, role in zip(("CoN.local", "gs", "rs", "disk"),
                              ("Configuration", "Vmgs", "RuntimeState", "Scsi")):
        (source / filename).write_bytes(filename.encode())
        item = {"SourceFile": filename, "File": filename, "Role": role}
        if role == "Scsi":
            item.update(ControllerId=layout["SessionId"], Lun=2, Depth=0)
        items.append(item)
    layout.update(Version=1, Members=items)

    def generate(name, *flags):
        items[0]["File"] = name
        raw = json.dumps(layout).encode()
        (source / "source-layout.json").write_bytes(raw)
        pin = digest(raw)
        return run("GenerateMigrationStageManifest", source, pin, *flags), pin

    def copy(name, raw, pin, *flags):
        return run("CopyMigrationStage", source, name, pin, digest(raw),
                   "--max-logical-bytes", 1024, *flags, input_bytes=raw)

    for name in ("CON", "con.txt", "PrN", "aUx.bin", "nUl.tar.gz", "cOm1.vhdx", "LPT9..data"):
        result, _ = generate(name, STRICT)
        assert result.returncode and not result.stdout, result

    # A reserved Linux source filename is allowed when mapped to a valid destination.
    strict, pin = generate("config.7b", STRICT)
    assert strict.returncode == 0, strict
    legacy, _ = generate("config.7b")
    assert legacy.stdout == strict.stdout
    stage = parent / "valid"
    try:
        result = copy(stage.name, strict.stdout, pin, STRICT)
        assert result.returncode == 0, result
        assert json.loads(result.stdout)["WindowsDestinationLeafNamesVerified"] is True
        result = run("VerifyMigrationStage", stage, digest(strict.stdout), STRICT)
        assert result.returncode == 0, result
        receipt = json.loads(result.stdout)
        assert receipt["WindowsDestinationLeafNamesVerified"] is True and receipt["WriterAuthorized"] is False
    finally:
        if stage.is_dir():
            stage.chmod(0o700)

    # A byte-valid Linux-only stage must continue to work without the flag.
    legacy, pin = generate("NuL.backup")
    assert legacy.returncode == 0, legacy
    blocked = copy("blocked", legacy.stdout, pin, STRICT)
    assert blocked.returncode and not blocked.stdout and not (parent / "blocked").exists(), blocked
    stage = parent / "legacy"
    try:
        result = copy(stage.name, legacy.stdout, pin)
        assert result.returncode == 0, result
        result = run("VerifyMigrationStage", stage, digest(legacy.stdout))
        assert result.returncode == 0 and not json.loads(result.stdout)["WindowsDestinationLeafNamesVerified"], result
        result = run("VerifyMigrationStage", stage, digest(legacy.stdout), STRICT)
        assert result.returncode and not result.stdout, result
    finally:
        if stage.is_dir():
            stage.chmod(0o700)

    # A device name is only reserved when it is the entire first stem.
    result, _ = generate("NUL-archive.txt", STRICT)
    assert result.returncode == 0, result
print("Windows destination naming: strict and legacy producer/copy/verifier round trips passed")
