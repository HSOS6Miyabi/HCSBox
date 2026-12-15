import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

tool = Path(__file__).resolve().parents[1] / "Tools" / "VerifyMigrationStage.py"
with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    uid = "38a98d54-b2eb-4e6d-af25-bd6df548d382"
    data = dict.fromkeys(("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"), uid)
    data.update(Version=1, Members=[])
    for name, role in zip(("config", "gs", "rs", "disk", "base"), ("Configuration", "Vmgs", "RuntimeState", "Scsi", "Scsi")):
        payload = name.encode()
        (root / name).write_bytes(payload)
        row = dict(File=name, Role=role, Size=len(payload), Sha256=hashlib.sha256(payload).hexdigest())
        if role == "Scsi":
            row.update(ControllerId=uid, Lun=0, Depth=int(name == "base"))
        data["Members"].append(row)

    def check(accept, expected=None):
        raw = json.dumps(data).encode()
        (root / "stage.json").write_bytes(raw)
        run = subprocess.run([sys.executable, str(tool), str(root),
                              expected or hashlib.sha256(raw).hexdigest()], capture_output=True, text=True, timeout=10)
        assert (run.returncode == 0) == accept, run
        if accept:
            reply = json.loads(run.stdout)
            assert reply["OfflineBytesVerified"] and not reply["WriterAuthorized"] and not reply["ForwardMigrationEligible"]
        else:
            assert not run.stdout

    check(True)
    check(False, "0" * 64)
    data["Members"][-1]["Depth"] = 2
    check(False)
    data["Members"][-1]["Depth"] = 1
    (root / "disk").write_bytes(b"evil")
    check(False)
    (root / "disk").unlink()
    (root / "disk").symlink_to("base")
    check(False)
    (root / "disk").unlink()
    (root / "disk").hardlink_to(root / "base")
    check(False)
    (root / "disk").unlink()
    (root / "disk").write_bytes(b"disk")
    data["Members"][-1]["File"] = "../base"
    check(False)

    data["Members"][-1]["File"] = "base"
    (root / "disk").unlink()
    os.mkfifo(root / "disk")
    check(False)
    os.unlink(root / "disk")
    (root / "disk").write_bytes(b"disk")
    data["Members"].pop(0)
    check(False)
print("9 offline destination verification CLI cases passed")
