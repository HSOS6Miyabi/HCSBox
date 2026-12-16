#!/usr/bin/env python3
"""Read-only preflight for the later, separately authorized HCS native acceptance."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys
import uuid
import zipfile
import zlib

HOST_CASE = "windows-host-install"
HOST_PACKAGES = {"host_previous_package", "host_update_package"}
HOST_REQUIRED = {"nanabox.exe", "nanabox.desktophost.exe", "resources.pri"}
ZIP_CAP = 256 * 1024 * 1024
HOST_MEMBER_CAP = 256 * 1024 * 1024
HOST_EXPANDED_CAP = 512 * 1024 * 1024

GATES = {
    HOST_CASE: (
        ("windows_vm", "host_install_lab", "host_installer", "host_previous_package", "host_update_package"),
        ("Reserve a disposable administrator-approved Windows HCS host; verify the source, installer, both packages and VM ownership.",
         "Use the older package on the disposable host and read the live managed worker identity before updating the desktop package.",
         "Verify new desktop shortcuts and uninstall registration; prove the same original worker remains running by exact native readback.",
         "Exercise failed cutover and verify the prior activation and active worker; clean only journaled lab resources.")),
    "windows-guest-tool": (
        ("windows_vm", "windows_boot", "windows_setup", "windows_update"),
        ("Boot a clean Windows guest from verified media; match owned runtime ID.",
         "Install current Guest Tool and confirm supported services, package version and authenticated query.",
         "Run verified newer installer; confirm exact new version and retained pairing.",
         "Uninstall; confirm service removal, query no longer succeeds, and clean owned guest.")),
    "linux-networkd-reload": (
        ("linux_vm", "linux_boot", "linux_guest_tool", "networkd_lab"),
        ("Boot a disposable systemd-networkd guest on an isolated lab segment.",
         "Record live and matching on-disk owned profile; save a next-reload edit.",
         "Confirm live state unchanged before guest-side reload; reload inside guest only.",
         "Verify live state matches the saved profile after reload; clean owned guest.")),
    "windows-vss": (
        ("windows_vm", "windows_boot", "windows_setup", "vss_test_volume"),
        ("Use a clean owned guest with VSS-capable test volume and active healthy writers.",
         "Perform application-consistent checkpoint under controlled writes, independently verify writer and provider evidence and thaw.",
         "Restore only to another owned disposable instance; verify resulting application data; clean owned resources.")),
    "stopped-checkpoint-recovery": (
        ("windows_vm", "windows_boot", "checkpoint_storage_lab"),
        ("Reserve a disposable, stopped Windows VM and fixed-volume checkpoint scratch space; confirm ownership and no external consumers.",
         "Use an approved owned incomplete Create/Restore preparation fixture; compare raw configuration bytes before and after metadata-only no-op recovery.",
         "Record exact catalog settlement, orphan retention and rejection on drift; verify no merge, replay, or external disk changes.",
         "Inspect stopped-deletion evidence for legacy hold and modern incomplete/config-only/committed states using owned prepared evidence; never create an ambiguous live merge.")),
    "gpu-pv": (
        ("windows_vm", "windows_boot", "gpu_pv_lab"),
        ("Obtain exclusive maintenance approval for the explicitly lab-reserved partitionable GPU allocation.",
         "Confirm native GPU-PV assignment and guest workload on the reserved hardware, then remove only the test assignment.")),
    "gpu-dda": (
        ("windows_vm", "windows_boot", "gpu_dda_lab"),
        ("Use a dedicated, non-production, pre-vetted assignable PCI device, never the primary or an in-use device.",
         "Record host baseline; exercise owned assignment and guest workload; return device to original host state and verify readback.")),
    "dual-host": (
        ("linux_vm", "linux_boot", "dual_host_lab"),
        ("Verify two distinct dedicated HCS lab hosts, isolated link and independently verified compatible storage and builds.",
         "Exercise only the exact implemented native migration gate; unsupported forward cutover remains an explicit skip.",
         "Read back identity, state and storage evidence on both hosts; clean owned test resources on both.")),
}
FILES = {"windows_boot", "windows_setup", "windows_update", "linux_boot", "linux_guest_tool", "host_installer"} | HOST_PACKAGES
VMS = {"windows_vm", "linux_vm"}
RESERVATIONS = {"networkd_lab", "vss_test_volume", "gpu_pv_lab", "gpu_dda_lab", "dual_host_lab", "checkpoint_storage_lab", "host_install_lab"}
REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)


def need(ok, msg):
    if not ok:
        raise ValueError(msg)


def physical(path, directory=False):
    if not path.is_absolute() or path.drive.startswith(("\\\\", "//")) or path.anchor == "//":
        raise ValueError("only absolute local paths are allowed")
    for part in reversed((path, *path.parents)):
        info = part.lstat()
        need(not stat.S_ISLNK(info.st_mode)
             and not getattr(info, "st_file_attributes", 0) & REPARSE,
             "symbolic link or reparse point in scope")
        if part != path or directory:
            need(stat.S_ISDIR(info.st_mode), "non-directory scope ancestor")
        else:
            need(stat.S_ISREG(info.st_mode) and info.st_nlink == 1,
                 "input must be an ordinary, single-link file")
    return path


def unique_pairs(pairs):
    result = {}
    for key, value in pairs:
        need(key not in result, "duplicate JSON key")
        result[key] = value
    return result


def digest_stream(stream, prefix=b""):
    h = hashlib.sha256(prefix)
    for data in iter(lambda: stream.read(1024 * 1024), b""):
        h.update(data)
    return h.hexdigest()


def sha256(path):
    with path.open("rb") as stream:
        return digest_stream(stream)


def package_leaf(name):
    return (isinstance(name, str)
            and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,160}", name)
            and not name.endswith(".")
            and name.split(".", 1)[0].upper() not in {
                "CON", "PRN", "AUX", "NUL",
                *(f"COM{n}" for n in range(10)), *(f"LPT{n}" for n in range(10)),
            })


def payload_digest(stream, executable):
    if not executable:
        return digest_stream(stream)
    header = stream.read(64)
    need(len(header) == 64 and header[:2] == b"MZ", "invalid host DOS header")
    pe_offset, = struct.unpack_from("<I", header, 60)
    need(64 <= pe_offset <= 1024 * 1024, "invalid host PE offset")
    remainder = stream.read(pe_offset - 64 + 24)
    pe = remainder[pe_offset - 64:]
    need(len(pe) == 24 and pe[:4] == b"PE\0\0", "invalid host PE header")
    machine, = struct.unpack_from("<H", pe, 4)
    characteristics, = struct.unpack_from("<H", pe, 22)
    need(machine == 0x8664 and characteristics & 2 and not characteristics & 0x2000,
         "host package requires x64 executable images")
    return digest_stream(stream, header + remainder)


def host_package(path, expected):
    # Same open file for the external digest and ZIP members. No extraction or
    # execution; future privileged use must still pin and revalidate the files.
    try:
        with path.open("rb") as stream:
            before = os.fstat(stream.fileno())
            need(0 < before.st_size <= ZIP_CAP, "host package archive outside size limit")
            need(digest_stream(stream) == expected, "host package ZIP SHA-256 mismatch")
            stream.seek(0)
            with zipfile.ZipFile(stream) as archive:
                entries = {}
                for info in archive.infolist():
                    mode = stat.S_IFMT(info.external_attr >> 16)
                    name = info.orig_filename
                    need(package_leaf(name) and name.lower() not in entries and name == info.filename
                         and not info.is_dir() and mode in (0, stat.S_IFREG)
                         and not info.external_attr & REPARSE
                         and not info.flag_bits & 1
                         and info.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
                         and 0 < info.file_size <= HOST_MEMBER_CAP, "invalid host package member")
                    entries[name.lower()] = info
                need(4 <= len(entries) <= 258 and sum(i.file_size for i in entries.values()) <= HOST_EXPANDED_CAP,
                     "host package file set or size outside limits")
                manifest = entries.get("package.json")
                need(manifest is not None and manifest.file_size <= 1024 * 1024, "missing or oversize host package manifest")
                spec = json.loads(archive.read(manifest).decode("utf-8-sig"), object_pairs_hook=unique_pairs)
                need(isinstance(spec, dict) and type(spec.get("Version")) is int and spec["Version"] == 1
                     and spec.get("Architecture") == "x64" and isinstance(spec.get("Files"), list),
                     "invalid host package manifest")
                declared = {}
                for item in spec["Files"]:
                    need(isinstance(item, dict) and package_leaf(item.get("Name"))
                         and type(item.get("Size")) is int
                         and isinstance(item.get("SHA256"), str)
                         and re.fullmatch(r"[0-9a-fA-F]{64}", item["SHA256"]), "invalid manifest member")
                    key = item["Name"].lower()
                    info = entries.get(key)
                    need(key not in declared and key not in {"package.json", "uninstall-hcsbox.ps1"}
                         and info is not None and info.filename == item["Name"]
                         and info.file_size == item["Size"], "host package member set or size does not match manifest")
                    with archive.open(info) as payload:
                        actual = payload_digest(payload, key in HOST_REQUIRED - {"resources.pri"})
                    need(actual == item["SHA256"].lower(), "host package member SHA-256 mismatch")
                    declared[key] = actual
                need(HOST_REQUIRED <= declared.keys(), "host package lacks the runtime service files")
                need(entries.keys() - declared.keys() <= {"package.json", "installhcsbox.ps1"},
                     "unlisted file in host package")
                if "installhcsbox.ps1" in entries and "installhcsbox.ps1" not in declared:
                    with archive.open(entries["installhcsbox.ps1"]) as script:
                        declared["installhcsbox.ps1"] = digest_stream(script)
            after = os.fstat(stream.fileno())
            need((before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                 (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns, after.st_ctime_ns),
                 "host package changed during validation")
            return {"binary_sha256": declared["nanabox.exe"],
                    "embedded_installer_sha256": declared.get("installhcsbox.ps1")}
    except (zipfile.BadZipFile, UnicodeError, RuntimeError, NotImplementedError, zlib.error):
        raise ValueError("invalid host package ZIP") from None


def checked_plan(root, expected_source=None):
    # Canonical spelling, no parent traversal. This is not a handle/ACL trust proof;
    # the future operator must revalidate and pin all inputs at time of use.
    need(".." not in root.parts, "parent traversal in root")
    root = physical(root, directory=True)
    match = re.fullmatch(r"HCSBox-Acceptance-([0-9a-f]{32})", root.name)
    need(match is not None and uuid.UUID(hex=match[1]).version == 4,
         "root must be a dedicated HCSBox-Acceptance-<lowercase UUIDv4 hex> directory")
    token = match[1]
    manifest = physical(root / "acceptance.json")
    with manifest.open("rb") as stream:
        raw = stream.read(65537)
    need(len(raw) <= 65536, "oversize manifest")
    spec = json.loads(raw.decode("utf-8"), object_pairs_hook=unique_pairs)
    need(isinstance(spec, dict) and set(spec) == {"schema", "lab_id", "source_commit", "inputs"},
         "wrong manifest fields")
    need(type(spec["schema"]) is int and spec["schema"] == 1 and spec["lab_id"] == token,
         "manifest must bind the exact lab ID and schema")
    need(isinstance(spec["source_commit"], str) and
         re.fullmatch(r"[0-9a-f]{40}", spec["source_commit"]), "pin the full source commit")
    if expected_source is not None:
        need(re.fullmatch(r"[0-9a-f]{40}", expected_source) and spec["source_commit"] == expected_source,
             "manifest does not match the independently pinned source commit")
    inputs = spec["inputs"]
    need(isinstance(inputs, dict) and inputs.keys() <= FILES | VMS | RESERVATIONS | {"host_binary"},
         "unknown input role")
    used = set()
    packages = {}
    for role, value in inputs.items():
        if role in VMS:
            # Intent only. Never search for or adopt a VM by its name.
            need(value == f"HCSBoxAcceptance-{token}-{role}", f"{role}: not the minted lab alias")
        elif role in RESERVATIONS:
            need(isinstance(value, str) and value.startswith(f"lab-{token}-")
                 and re.fullmatch(r"[a-z0-9-]{1,40}", value[len(token)+5:]),
                 f"{role}: expected a lab reservation reference (not a host/device selector)")
            need(value not in used, "reservation reference reused")
            used.add(value)
        else:
            need(isinstance(value, dict) and set(value) == {"path", "sha256"}
                 and isinstance(value["path"], str) and isinstance(value["sha256"], str)
                 and re.fullmatch(r"[0-9a-f]{64}", value["sha256"]), f"{role}: expected path and SHA-256")
            parts = value["path"].split("/")
            need(len(parts) >= 2 and parts[0] == "inputs" and all(
                re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9._-]{0,127}", p)
                and not p.endswith(".")
                and p.split(".")[0].upper() not in {
                    "CON", "PRN", "AUX", "NUL",
                    *(f"COM{n}" for n in range(10)), *(f"LPT{n}" for n in range(10)),
                } for p in parts), f"{role}: inputs/ relative path required")
            path_key = value["path"].lower()
            need(path_key not in used, "artifact reused across roles")
            used.add(path_key)
            path = physical(root.joinpath(*parts))
            if role in HOST_PACKAGES:
                packages[role] = host_package(path, value["sha256"])
            else:
                if role in {"windows_setup", "windows_update", "linux_guest_tool"}:
                    need(path.stat().st_size > 0, f"{role}: installer artifact is empty")
                if role == "host_installer":
                    need(path.name.lower() == "installhcsbox.ps1" and 0 < path.stat().st_size <= 1024 * 1024,
                         "expected the pinned InstallHCSBox.ps1")
                need(sha256(path) == value["sha256"], f"{role}: SHA-256 mismatch")
    update = packages.get("host_update_package")
    previous = packages.get("host_previous_package")
    if update:
        if "host_binary" in inputs:
            need(update["binary_sha256"] == inputs["host_binary"]["sha256"],
                 "host update package does not contain the pinned host executable")
        script = update["embedded_installer_sha256"]
        if script is not None and "host_installer" in inputs:
            need(script == inputs["host_installer"]["sha256"],
                 "embedded update installer does not match the pinned installer")
    if update and previous:
        need(update["binary_sha256"] != previous["binary_sha256"],
             "desktop update requires two different host executable builds")
    if "windows_setup" in inputs and "windows_update" in inputs:
        need(inputs["windows_setup"]["sha256"] != inputs["windows_update"]["sha256"],
             "upgrade needs two different installers")
    cases = {}
    for gate, (requires, evidence) in GATES.items():
        missing = sorted(set(("host_binary", *requires)) - inputs.keys())
        if expected_source is None:
            missing.append("independent_source_pin")
        cases[gate] = {
            "status": "skip-missing-prerequisites" if missing else "staged-not-run",
            "missing": missing,
            "evidence_required": evidence,
        }
    return {"lab_id": token, "source_commit": spec["source_commit"], "mode": "read-only-preflight",
            "live_checks_run": 0, "independent_source_pin_verified": expected_source is not None,
            "verified_hash_inputs": sorted(
                role for role, item in inputs.items() if isinstance(item, dict)),
            "verified_host_packages": packages, "cases": cases}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True, type=Path, help="absolute path of newly created lab directory")
    p.add_argument("--source-commit", help="independently pinned 40-character source SHA (required to stage any case)")
    args = p.parse_args()
    try:
        print(json.dumps(checked_plan(args.root, args.source_commit), indent=2))
    except (OSError, ValueError, RecursionError) as exc:
        # Avoid leaking any input pathname (or untrusted input text) from filesystem exceptions.
        msg = "unreadable or missing lab input" if isinstance(exc, OSError) else str(exc)
        print(f"preflight refused: {msg}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
