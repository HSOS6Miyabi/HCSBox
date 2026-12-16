import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

tool = Path(__file__).resolve().parents[1] / "Tools" / "VerifyMigrationStage.py"
cli_cases = 0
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

    def check(accept, expected=None, flags=(), selected=False, native=None, native_digest=None):
        global cli_cases
        cli_cases += 1
        raw = json.dumps(data).encode()
        (root / "stage.json").write_bytes(raw)
        extra = []
        stdin = None
        if native is not None:
            stdin = native if isinstance(native, str) else json.dumps(native)
            extra = ["--expected-source-expectation-sha256",
                     native_digest or hashlib.sha256(stdin.encode()).hexdigest()]
        run = subprocess.run([sys.executable, str(tool), str(root),
                              expected or hashlib.sha256(raw).hexdigest(), *flags, *extra], input=stdin, capture_output=True, text=True, timeout=10)
        assert (run.returncode == 0) == accept, run
        if accept:
            reply = json.loads(run.stdout)
            assert reply["ClosedStageVerified"] and reply["SelectedIdentitiesVerified"] is selected
            assert reply["NativeSourceExpectationVerified"] is (native is not None)
            assert reply["OfflineBytesVerified"] and not reply["WriterAuthorized"] and not reply["ForwardMigrationEligible"]
        else:
            assert not run.stdout

    check(True)
    logical = sum(row["Size"] for row in data["Members"])
    check(True, flags=("--max-logical-bytes", str(logical)))
    check(False, flags=("--max-logical-bytes", str(logical-1)))
    check(False, flags=("--max-logical-bytes", "0"))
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
    def manifest_only(stack, directory, name):
        assert name == "stage.json", "over-budget plan opened a member"
        return original_regular(stack, directory, name)
    verifier.regular = manifest_only
    manifest = (root / "stage.json").read_bytes()
    try:
        verifier.verify(str(root), hashlib.sha256(manifest).hexdigest(), max_logical_bytes=1)
        raise AssertionError("over-budget stage accepted")
    except ValueError as error:
        assert str(error) == "staging exceeds logical-byte budget"
    verifier.regular = original_regular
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
    expectation = {key: data[key] for key in ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId")}
    expectation.update(Version=1, SourceRuntimeScope="EnrolledHistorical",
                       ConfigurationSha256=data["Members"][0]["Sha256"], Members=[])
    for index, row in enumerate(data["Members"]):
        item = {k: row[k] for k in ("Role", "ControllerId", "Lun", "Depth") if k in row}
        expectation["Members"].append(dict(item, BackingGroup=index))
    check(True, native=expectation, flags=flags, selected=True)
    check(False, native=expectation, native_digest="0" * 64)
    check(False, native="x" * (256 * 1024 + 1))
    for field, replacement in [("SourceRuntimeScope", "Current"), ("ConfigurationSha256", "f" * 64),
                               ("SourceRuntimeId", data["TargetKernelId"])]:
        bad = copy.deepcopy(expectation)
        bad[field] = replacement
        check(False, native=bad)
    for field, replacement in [("ControllerId", "scsi0"), ("Lun", 1), ("Depth", 2), ("BackingGroup", True)]:
        bad = copy.deepcopy(expectation)
        bad["Members"][-1][field] = replacement
        check(False, native=bad)
    bad = copy.deepcopy(expectation)
    bad["Members"][-1] = bad["Members"][-2]
    check(False, native=bad)
    bad = copy.deepcopy(expectation)
    bad["Members"][-1]["BackingGroup"] = bad["Members"][-2]["BackingGroup"]
    check(False, native=bad)
    duplicate = json.dumps(expectation).replace('"Version": 1', '"Version": 1, "Version": 1')
    check(False, native=duplicate)
    # One parent copied as two separate files may represent a shared source
    # group, but only when both separately pinned destination bytes match.
    extra = []
    for original in data["Members"][-2:]:
        leaf = original["File"] + "2"
        payload = (root / original["File"]).read_bytes()
        (root / leaf).write_bytes(payload)
        extra.append(dict(original, File=leaf, Lun=1))
    data["Members"].extend(extra)
    shared = copy.deepcopy(expectation)
    shared["Members"].extend([dict(expectation["Members"][-2], Lun=1, BackingGroup=5),
                              dict(expectation["Members"][-1], Lun=1)])
    check(True, native=shared)
    different_parent = b"oops"
    (root / "base2").write_bytes(different_parent)
    data["Members"][-1]["Sha256"] = hashlib.sha256(different_parent).hexdigest()
    check(False, native=shared)
    (root / "base2").write_bytes((root / "base").read_bytes())
    data["Members"][-1]["Sha256"] = data["Members"][4]["Sha256"]

    # Both shared-parent copies have the exact same bytes, but the source
    # expectation must also give that single backing object one parent history.
    def add_grandparent(name, lun, group):
        payload = b"identical-backing-bytes"
        (root / name).write_bytes(payload)
        role = dict(Role="Scsi", ControllerId=uid, Lun=lun, Depth=2)
        data["Members"].append(dict(role, File=name, Size=len(payload), Sha256=hashlib.sha256(payload).hexdigest()))
        shared["Members"].append(dict(role, BackingGroup=group))

    add_grandparent("grandparent", 0, 7)
    check(True)  # byte-only verification still makes no source history claim
    check(False, native=shared)  # parent is terminal on just one disk
    add_grandparent("grandparent2", 1, 8)
    check(False, native=shared)  # different backing objects, even with identical bytes
    shared["Members"][-1]["BackingGroup"] = 7
    check(True, native=shared)
    reordered = copy.deepcopy(shared)
    reordered["Members"].reverse()
    check(True, native=reordered)
    del data["Members"][-4:]
    for name in ("disk2", "base2", "grandparent", "grandparent2"):
        (root / name).unlink()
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
print(f"{cli_cases} offline destination CLI cases and 1 concurrent inventory fixture passed")
