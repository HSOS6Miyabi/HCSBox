import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "Tools"
uid = "4d9b1223-4dee-434e-9a40-9cefeb8b0669"
with tempfile.TemporaryDirectory() as temporary:
    src = Path(temporary) / "source"
    dst = Path(temporary) / "destination"
    src.mkdir()
    dst.mkdir()
    layout = dict.fromkeys(("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"), uid)
    layout.update(Version=1, Members=[])
    for i, role in enumerate(("Configuration", "Vmgs", "RuntimeState", "Scsi", "Scsi")):
        payload = f"fixture-{i}".encode()
        name = f"leaf-{i}"
        target = f"dest-{i}"
        (src / name).write_bytes(payload)
        (dst / target).write_bytes(payload)
        entry = dict(Role=role, SourceFile=name, File=target)
        if role == "Scsi":
            entry.update(ControllerId=uid, Lun=4, Depth=i-3)
        layout["Members"].append(entry)

    def check(accepted, expected=None):
        raw = json.dumps(layout).encode()
        (src / "source-layout.json").write_bytes(raw)
        result = subprocess.run([sys.executable, str(tools / "GenerateMigrationStageManifest.py"),
                                 str(src), expected or hashlib.sha256(raw).hexdigest()],
                                capture_output=True)
        assert (result.returncode == 0) == accepted, result
        if not accepted:
            assert not result.stdout
        return result.stdout

    manifest = check(True)
    assert b"SourceFile" not in manifest and b"leaf-" not in manifest
    (dst / "stage.json").write_bytes(manifest)
    run = subprocess.run([sys.executable, str(tools / "VerifyMigrationStage.py"), str(dst),
                          hashlib.sha256(manifest).hexdigest()], capture_output=True, check=True)
    assert json.loads(run.stdout)["WriterAuthorized"] is False
    check(False, "0" * 64)
    layout["Members"][-1]["Depth"] = 2
    check(False)
    layout["Members"][-1]["Depth"] = 1
    layout["Members"][-1]["File"] = "DEST-3"
    check(False)
    layout["Members"][-1]["File"] = "dest-4"
    (src / "leaf-4").unlink()
    (src / "leaf-4").symlink_to("leaf-3")
    check(False)
    (src / "leaf-4").unlink()
    (src / "leaf-4").hardlink_to(src / "leaf-3")
    check(False)
print("6 producer CLI cases passed, including real producer-to-verifier round trip")
