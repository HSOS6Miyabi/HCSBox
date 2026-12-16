"""Exact v2 controller vocabulary through the real ordinary Linux staging CLI."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parents[1] / "Tools"
DEFAULT = "NanaBox Scsi Controller"
CONTROLLER = "3d6896e6-2890-433e-b0ac-cea345fd4011"
STRICT = "--windows-destination-names"
assert os.geteuid() != 0, "fixture needs an ordinary user"


def encode(data):
    return json.dumps(data, sort_keys=True, separators=(",", ":")).encode() + b"\n"


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def run(tool, *args, payload=None):
    return subprocess.run([sys.executable, "-B", str(TOOLS / (tool + ".py")), *map(str, args)],
                          input=payload, capture_output=True, timeout=8)


def rejected(result):
    assert result.returncode and not result.stdout, result


with tempfile.TemporaryDirectory() as temp:
    parent = Path(temp)
    source = parent / "source"
    source.mkdir()
    ids = {key: f"48707707-8f1b-4da1-84d9-{i:012}" for i, key in enumerate(
        ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"), 1)}
    items = [dict(Role=role, File=file, SourceFile=file) for role, file in
             (("Configuration", "config.7b"), ("Vmgs", "guest.vmgs"), ("RuntimeState", "state.vmrs"),
              ("Scsi", "leaf.vhdx"), ("Scsi", "parent.vhdx"), ("Scsi", "second.vhdx"))]
    for item in items:
        (source / item["SourceFile"]).write_bytes(item["SourceFile"].encode())
    items[3].update(ControllerId=DEFAULT, ControllerKind="HcsSymbolic", Lun=2, Depth=0)
    items[4].update(ControllerId=DEFAULT, ControllerKind="HcsSymbolic", Lun=2, Depth=1)
    items[5].update(ControllerId=CONTROLLER, Lun=8, Depth=0)
    layout = dict(ids, Version=2, Members=items)

    def produce(data):
        body = encode(data)
        (source / "source-layout.json").write_bytes(body)
        return run("GenerateMigrationStageManifest", source, sha(body), STRICT), sha(body)

    result, pin = produce(layout)
    assert result.returncode == 0, result
    manifest_raw = result.stdout
    manifest = json.loads(manifest_raw)
    assert manifest["Version"] == 2
    assert all(row.get("ControllerKind") == "HcsSymbolic" for row in manifest["Members"][3:5])
    assert "ControllerKind" not in manifest["Members"][5]
    stage = parent / "stage"
    try:
        result = run("CopyMigrationStage", source, stage.name, pin, sha(manifest_raw),
                     "--max-logical-bytes", 1024, STRICT, payload=manifest_raw)
        assert result.returncode == 0, result
        assert (stage / "stage.json").read_bytes() == manifest_raw
        expected = dict(ids, Version=2, SourceRuntimeScope="EnrolledHistorical",
                        ConfigurationSha256=manifest["Members"][0]["Sha256"],
                        Members=[dict({k: v for k, v in row.items() if k not in ("File", "Size", "Sha256")},
                                      BackingGroup=i) for i, row in enumerate(manifest["Members"])])

        def verify(expectation):
            raw = encode(expectation)
            return run("VerifyMigrationStage", stage, sha(manifest_raw), STRICT,
                       "--expected-source-expectation-sha256", sha(raw), payload=raw)

        result = verify(expected)
        assert result.returncode == 0, result
        receipt = json.loads(result.stdout)
        assert receipt["NativeSourceExpectationVerified"] and receipt["WindowsDestinationLeafNamesVerified"]
        assert not receipt["WriterAuthorized"] and not receipt["ForwardMigrationEligible"]

        bad = copy.deepcopy(expected)
        bad["Members"][4].pop("ControllerKind")
        rejected(verify(bad))
        bad = copy.deepcopy(expected)
        bad["Members"][3]["ControllerId"] = DEFAULT.lower()
        rejected(verify(bad))
        bad = copy.deepcopy(expected)
        bad["Version"] = 1
        rejected(verify(bad))
        bad = copy.deepcopy(expected)
        bad["Members"][5]["ControllerKind"] = "HcsSymbolic"
        rejected(verify(bad))
    finally:
        if stage.is_dir():
            stage.chmod(0o700)

    for field, value in (("ControllerKind", None), ("ControllerKind", "Guid"),
                         ("ControllerId", DEFAULT.lower()), ("ControllerId", "scsi0"),
                         ("ControllerId", CONTROLLER)):
        bad = copy.deepcopy(layout)
        if value is None:
            bad["Members"][4].pop(field)
        else:
            bad["Members"][4][field] = value
        rejected(produce(bad)[0])
    bad = copy.deepcopy(layout)
    bad["Version"] = 1
    rejected(produce(bad)[0])
    bad = copy.deepcopy(layout)
    for item in bad["Members"][3:5]:
        item.pop("ControllerKind")
        item["ControllerId"] = CONTROLLER
    rejected(produce(bad)[0])  # v2 without symbolic rows is not canonical.
    bad["Version"] = 1
    result, _ = produce(bad)
    assert result.returncode == 0 and json.loads(result.stdout)["Version"] == 1
print("Exact typed symbolic controller v2 and unchanged GUID-only v1 staging CLI passed")
