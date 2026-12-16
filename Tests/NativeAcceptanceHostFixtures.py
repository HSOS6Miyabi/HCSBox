"""Synthetic fixtures for the host installer acceptance tools; never execute as assets."""
from datetime import datetime, timedelta, timezone
import hashlib
import io
import json
from pathlib import Path
import struct
import uuid
import zipfile

INSTALLER = b"# Synthetic InstallHCSBox.ps1 for parser tests only\n"


def fake_pe(label, machine=0x8664):
    image = bytearray(88)
    image[:2] = b"MZ"
    struct.pack_into("<I", image, 60, 64)
    image[64:68] = b"PE\0\0"
    struct.pack_into("<H", image, 68, machine)
    struct.pack_into("<H", image, 86, 2)
    return bytes(image) + label.encode("ascii")


def package(binary, *, embedded=INSTALLER, corrupt=False, extra=None):
    payload = {"NanaBox.exe": binary,
               "NanaBox.DesktopHost.exe": fake_pe("fixture desktop host"),
               "resources.pri": b"synthetic PRI"}
    manifest = {"Version": 1, "Architecture": "x64", "Files": [
        {"Name": key, "Size": len(value), "SHA256": hashlib.sha256(value).hexdigest()}
        for key, value in payload.items()]}
    if corrupt:
        payload["resources.pri"] = b"X" * len(payload["resources.pri"])
    result = io.BytesIO()
    with zipfile.ZipFile(result, "w", zipfile.ZIP_DEFLATED) as out:
        out.writestr("package.json", json.dumps(manifest))
        for name, value in payload.items():
            out.writestr(name, value)
        if embedded is not None:
            out.writestr("InstallHCSBox.ps1", embedded)
        if extra is not None:
            out.writestr(extra, b"not in the manifest")
    return result.getvalue()


def add_asset(root, assets, name, data, filename=None):
    relative = "inputs/" + (filename or name)
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    assets[name] = {"path": relative, "sha256": hashlib.sha256(data).hexdigest()}


def add_host_assets(root, assets):
    new_binary = fake_pe("candidate host")
    add_asset(root, assets, "host_binary", new_binary, "NanaBox.exe")
    add_asset(root, assets, "host_installer", INSTALLER, "InstallHCSBox.ps1")
    add_asset(root, assets, "host_previous_package", package(fake_pe("prior host")), "previous.zip")
    add_asset(root, assets, "host_update_package", package(new_binary), "update.zip")


def mock_worker_captures(root, binding, measured_at, *, tweak_before=None, tweak_after=None):
    stamp = datetime.strptime(measured_at, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
    case = root / "evidence" / "windows-host-install"
    case.mkdir(parents=True, exist_ok=True)
    runtime_id = "{" + str(uuid.uuid4()) + "}"
    hashes = {}
    for capture, elapsed, tweak in (("before", 2, tweak_before), ("after", 1, tweak_after)):
        observation = dict(binding, capture=capture,
                           captured_at=(stamp - timedelta(seconds=elapsed)).strftime("%Y-%m-%dT%H:%M:%SZ"),
                           response={"Success": True, "State": "Running",
                                     "Name": f"HCSBoxAcceptance-{binding['lab_id']}-windows_vm",
                                     "RuntimeId": runtime_id, "ProcessId": 1234,
                                     "ProcessCreationTime": 134089200000000001, "Generation": 1})
        if tweak is not None:
            tweak(observation)
        blob = json.dumps(observation).encode("utf-8")
        (case / f"worker-{capture}.json").write_bytes(blob)
        hashes[capture] = hashlib.sha256(blob).hexdigest()
    return hashes
