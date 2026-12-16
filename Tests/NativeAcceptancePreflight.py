#!/usr/bin/env python3
"""Read-only preflight for the later, separately authorized HCS native acceptance."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import sys
import uuid

GATES = {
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
FILES = {"windows_boot", "windows_setup", "windows_update", "linux_boot", "linux_guest_tool"}
VMS = {"windows_vm", "linux_vm"}
RESERVATIONS = {"networkd_lab", "vss_test_volume", "gpu_pv_lab", "gpu_dda_lab", "dual_host_lab", "checkpoint_storage_lab"}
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


def sha256(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(data)
    return h.hexdigest()


def checked_plan(root):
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
    inputs = spec["inputs"]
    need(isinstance(inputs, dict) and inputs.keys() <= FILES | VMS | RESERVATIONS | {"host_binary"},
         "unknown input role")
    used = set()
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
            need(sha256(path) == value["sha256"], f"{role}: SHA-256 mismatch")
    if "windows_setup" in inputs and "windows_update" in inputs:
        need(inputs["windows_setup"]["sha256"] != inputs["windows_update"]["sha256"],
             "upgrade needs two different installers")
    cases = {}
    for gate, (requires, evidence) in GATES.items():
        missing = sorted(set(("host_binary", *requires)) - inputs.keys())
        cases[gate] = {
            "status": "skip-missing-prerequisites" if missing else "staged-not-run",
            "missing": missing,
            "evidence_required": evidence,
        }
    return {"lab_id": token, "source_commit": spec["source_commit"], "mode": "read-only-preflight",
            "live_checks_run": 0, "verified_hash_inputs": sorted(
                role for role, item in inputs.items() if isinstance(item, dict)), "cases": cases}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True, type=Path, help="absolute path of newly created lab directory")
    args = p.parse_args()
    try:
        print(json.dumps(checked_plan(args.root), indent=2))
    except (OSError, ValueError, RecursionError) as exc:
        # Avoid leaking any input pathname (or untrusted input text) from filesystem exceptions.
        msg = "unreadable or missing lab input" if isinstance(exc, OSError) else str(exc)
        print(f"preflight refused: {msg}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
