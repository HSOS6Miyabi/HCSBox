"""Check native expectation envelope separately from the generic offline verifier."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools"))
from VerifyMigrationStage import compare_source_expectation, verify


def digest(value):
    return hashlib.sha256(value).hexdigest()


def encoded(obj):
    return json.dumps(obj, sort_keys=True).encode("utf-8")


def plan(depths, *, shared=False):
    ids = {name: f"00000000-0000-0000-0000-{i:012x}" for i, name in enumerate(
        ("SessionId", "SourceRuntimeId", "TargetNamespaceId", "TargetKernelId"), 1)}
    manifest = dict(ids, Version=1, Members=[])
    source = dict(ids, Version=1, SourceRuntimeScope="EnrolledHistorical",
                  ConfigurationSha256=digest(b"x"), Members=[])
    groups = {}

    def add(role, backing, **slot):
        name = f"member{len(manifest['Members'])}"
        manifest["Members"].append(dict(Role=role, File=name, Size=1, Sha256=digest(b"x"), **slot))
        group = groups.setdefault(backing, len(groups))
        source["Members"].append(dict(Role=role, BackingGroup=group, **slot))

    for role in ("Configuration", "Vmgs", "RuntimeState"):
        add(role, role)
    for lun, depth_count in enumerate(depths):
        for depth in range(depth_count):
            backing = ("parent", depth) if shared and depth else (lun, depth)
            add("Scsi", backing, ControllerId="10000000-0000-0000-0000-000000000001",
                Lun=lun, Depth=depth)
    return manifest, source


def compare(manifest, source):
    proof = encoded(source)
    return compare_source_expectation(manifest, proof, digest(proof))


def expect_rejected(manifest, source):
    try:
        compare(manifest, source)
    except ValueError as error:
        assert "producer topology or enrollment limits" in str(error)
    else:
        raise AssertionError("a shape outside the native producer envelope was accepted")


compare(*plan([1] * 32))
expect_rejected(*plan([1] * 33))
compare(*plan([32] * 4, shared=True))
expect_rejected(*plan([32] * 4 + [1], shared=True))
compare(*plan([31, 31]))
expect_rejected(*plan([32, 31]))

# The same over-limit source shape remains an ordinary staged manifest when
# the caller does not request native expectation evidence.
manifest, source = plan([1] * 33)
with tempfile.TemporaryDirectory() as path:
    root = Path(path)
    raw = encoded(manifest)
    (root / "stage.json").write_bytes(raw)
    for row in manifest["Members"]:
        (root / row["File"]).write_bytes(b"x")
    result = verify(path, digest(raw))
    assert result["OfflineBytesVerified"] and not result["NativeSourceExpectationVerified"]
    assert not result["StorageConsistencyVerified"] and not result["ForwardMigrationEligible"]
    assert not result["WriterAuthorized"]

print("Six native topology/enrollment boundaries and generic staging acceptance passed")
