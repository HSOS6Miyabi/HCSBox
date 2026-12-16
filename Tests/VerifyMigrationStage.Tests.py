import hashlib
import importlib.util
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
    data = dict(SessionId=uid, SourceRuntimeId="adc74580-5cc9-4ea3-8700-10c04de9946f",
                TargetNamespaceId="f23c3038-9f47-4149-8e58-fbbbcea1e285",
                TargetKernelId="9b9301ba-b4ee-4e62-ac94-2517280cd8bc")
    data.update(Version=1, Members=[])
    for name, role in zip(("config", "gs", "rs", "disk", "base"), ("Configuration", "Vmgs", "RuntimeState", "Scsi", "Scsi")):
        payload = name.encode()
        (root / name).write_bytes(payload)
        row = dict(File=name, Role=role, Size=len(payload), Sha256=hashlib.sha256(payload).hexdigest())
        if role == "Scsi":
            row.update(ControllerId=uid, Lun=0, Depth=int(name == "base"))
        data["Members"].append(row)

    def check(accept, expected=None, flags=(), selected=False):
        raw = json.dumps(data).encode()
        (root / "stage.json").write_bytes(raw)
        run = subprocess.run([sys.executable, str(tool), str(root),
                              expected or hashlib.sha256(raw).hexdigest(), *flags], capture_output=True, text=True, timeout=10)
        assert (run.returncode == 0) == accept, run
        if accept:
            reply = json.loads(run.stdout)
            assert reply["ClosedStageVerified"] and reply["SelectedIdentitiesVerified"] is selected
            assert reply["OfflineBytesVerified"] and not reply["WriterAuthorized"] and not reply["ForwardMigrationEligible"]
        else:
            assert not run.stdout

    check(True)
    check(False, "0" * 64)
    (root / "ignored").write_bytes(b"unlisted")
    check(False)
    (root / "ignored").unlink()
    (root / "CONFIG").symlink_to("config")
    check(False)
    (root / "CONFIG").unlink()
    (root / "ignored").mkdir()
    check(False)
    (root / "ignored").rmdir()
    os.mkfifo(root / "ignored")
    check(False)
    (root / "ignored").unlink()
    flags = ["--expected-session-id", data["SessionId"],
             "--expected-source-runtime-id", data["SourceRuntimeId"],
             "--expected-target-namespace-id", data["TargetNamespaceId"],
             "--expected-target-kernel-id", data["TargetKernelId"]]
    check(True, flags=flags, selected=True)
    swapped = flags.copy()
    swapped[5], swapped[7] = swapped[7], swapped[5]
    check(False, flags=swapped)

    # Simulate a directory change after the initial closed-set check, while
    # the verifier is hashing files. The unsupported entry is not opened.
    spec = importlib.util.spec_from_file_location("stage_verifier_fixture", tool)
    verifier = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(verifier)
    original_regular = verifier.regular
    def introduce_after_closure(stack, directory, name):
        assert name != "late"
        result = original_regular(stack, directory, name)
        if name == "base":
            (root / "late").write_bytes(b"unexpected")
        return result
    verifier.regular = introduce_after_closure
    manifest = (root / "stage.json").read_bytes()
    try:
        verifier.verify(str(root), hashlib.sha256(manifest).hexdigest())
        raise AssertionError("late unlisted entry was accepted")
    except ValueError as error:
        assert str(error) == "unexpected staging entry"
    (root / "late").unlink()
    check(False, flags=flags[:2])
    for index in range(1, len(flags), 2):
        different = flags.copy()
        different[index] = "ba4990c9-8907-4bee-819b-e0c9cd00615a"
        check(False, flags=different)
    check(False, flags=flags[:-1] + ["00000000-0000-0000-0000-000000000000"])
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
print("21 offline destination CLI cases and 1 concurrent inventory fixture passed")
