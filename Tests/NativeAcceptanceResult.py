#!/usr/bin/env python3
"""Offline structure/integrity check for operator-recorded native acceptance results."""
import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import json
from pathlib import Path
import re
import sys

# Status-only invocations must not populate a checkout or lab with bytecode.
sys.dont_write_bytecode = True

from NativeAcceptancePreflight import checked_plan, GATES, need, physical, unique_pairs

ASSERTIONS = {
    "windows-guest-tool": (
        "owned-runtime-matched", "installed-services-and-version", "authenticated-query",
        "new-version-and-pairing-after-update", "uninstall-readback", "owned-cleanup"),
    "linux-networkd-reload": (
        "owned-runtime-matched", "owned-profile-saved", "live-unchanged-before-reload",
        "live-matches-after-reload", "owned-cleanup"),
    "windows-vss": (
        "owned-runtime-and-volume-matched", "writers-healthy", "native-checkpoint-and-thaw",
        "isolated-restore-data-verified", "owned-cleanup"),
    "stopped-checkpoint-recovery": (
        "stopped-owned-vm-and-storage-matched", "abandoned-preparation-original-bytes-preserved",
        "exact-catalog-settlement-and-drift-refused", "orphan-retention-without-replay",
        "legacy-deletion-held-and-modern-readback-distinguished", "owned-cleanup"),
    "gpu-pv": (
        "owned-hardware-reservation-matched", "native-partition-assignment",
        "guest-workload-verified", "owned-cleanup"),
    "gpu-dda": (
        "owned-hardware-reservation-matched", "host-device-baseline",
        "native-discrete-assignment", "guest-workload-verified", "device-returned-and-verified",
        "owned-cleanup"),
    "dual-host": (
        "two-distinct-owned-hosts", "compatible-builds-link-and-storage",
        "native-plan-and-inspect-evidence", "unsupported-cutover-not-attempted", "both-hosts-clean"),
}
SKIPS = {
    "missing-prerequisites", "no-operator-approval", "lab-unavailable",
    "not-supported-on-pinned-build", "unsafe-to-proceed",
}
MAX_AGE = timedelta(days=7)


def read_json(path, limit=65536):
    with physical(path).open("rb") as stream:
        raw = stream.read(limit + 1)
    need(len(raw) <= limit, "oversize result input")
    try:
        obj = json.loads(raw.decode("utf-8"), object_pairs_hook=unique_pairs)
    except (UnicodeError, ValueError, RecursionError):
        raise ValueError("invalid result JSON") from None
    need(isinstance(obj, dict), "expected result JSON object")
    return obj, hashlib.sha256(raw).hexdigest()


def schema(obj, keys):
    need(obj.keys() == set(keys.split()), "unexpected or missing result fields")


def when(text):
    need(isinstance(text, str) and re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z", text),
         "expected UTC timestamp")
    return datetime.strptime(text, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)


def verify(root, expected_source, now):
    need(bool(re.fullmatch(r"[0-9a-f]{40}", expected_source)), "pin the exact expected source SHA")
    need(".." not in root.parts, "parent traversal in root")
    manifest = root / "acceptance.json"
    _, manifest_hash = read_json(manifest)
    plan = checked_plan(root)
    _, current_hash = read_json(manifest)
    need(current_hash == manifest_hash, "prerequisite manifest changed during preflight")
    need(plan["source_commit"] == expected_source, "prerequisites belong to a different source commit")
    lab = plan["lab_id"]
    need(ASSERTIONS.keys() == GATES.keys(), "prerequisite and result case catalogs differ")
    cases = {name: {"status": "NOT_RUN"} for name in ASSERTIONS}
    status = {
        "mode": "offline-operator-record-verification",
        "source_commit": expected_source, "lab_id": lab,
        "prerequisite_manifest_sha256": manifest_hash,
        "live_checks_run": 0, "operator_authenticated": False, "cases": cases,
    }

    receipt_path = root / "acceptance-result.json"
    try:
        receipt_path.lstat()
    except FileNotFoundError:
        return status
    record, record_hash = read_json(receipt_path)
    schema(record, "schema source_commit lab_id manifest_sha256 operator recorded_at cases")
    need(type(record["schema"]) is int and record["schema"] == 1
         and record["source_commit"] == expected_source and record["lab_id"] == lab
         and record["manifest_sha256"] == manifest_hash, "receipt does not bind this source, lab and manifest")
    operator = record["operator"]
    need(isinstance(operator, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}", operator),
         "expected a scoped operator label")
    recorded = when(record["recorded_at"])
    need(now - MAX_AGE <= recorded <= now, "stale or future receipt")
    entries = record["cases"]
    need(isinstance(entries, dict) and entries.keys() <= ASSERTIONS.keys(), "unknown result case")
    used = set()
    for case, entry in entries.items():
        need(isinstance(entry, dict), "case must be an object")
        missing = plan["cases"][case]["missing"]
        if "skip_reason" in entry:
            schema(entry, "skip_reason")
            reason = entry["skip_reason"]
            need(isinstance(reason, str) and reason in SKIPS, "unknown skip reason")
            need((reason == "missing-prerequisites") == bool(missing),
                 "skip reason contradicts checked prerequisites")
            cases[case] = {"status": "SKIPPED", "reason": reason, "missing": missing}
            continue
        schema(entry, "assertions")
        need(not missing, "measurements supplied without complete checked prerequisites")
        assertions = entry["assertions"]
        need(isinstance(assertions, dict) and assertions.keys() == set(ASSERTIONS[case]),
             "wrong measured assertion set")
        failed = []
        for name, expected in assertions.items():
            need(isinstance(expected, str) and re.fullmatch(r"[0-9a-f]{64}", expected),
                 "expected exact observation SHA-256")
            observation, actual = read_json(root / "evidence" / case / (name + ".json"), limit=8192)
            need(actual == expected and actual not in used, "changed or reused observation")
            used.add(actual)
            schema(observation, "schema source_commit lab_id manifest_sha256 case assertion observed measured_at measurement")
            need(type(observation["schema"]) is int and observation["schema"] == 1
                 and observation["source_commit"] == expected_source and observation["lab_id"] == lab
                 and observation["manifest_sha256"] == manifest_hash
                 and observation["case"] == case and observation["assertion"] == name,
                 "observation does not bind this source, lab, manifest and assertion")
            measured = when(observation["measured_at"])
            need(now - MAX_AGE <= measured <= recorded, "stale or post-receipt observation")
            detail = observation["measurement"]
            need(isinstance(detail, str) and 0 < len(detail.strip()) <= 1024
                 and detail.isprintable(), "missing or invalid operator measurement text")
            need(type(observation["observed"]) is bool, "observed must be a JSON boolean")
            if not observation["observed"]:
                failed.append(name)
        cases[case] = {"status": "FAIL" if failed else "QUALIFIED",
                       "failed_assertions": sorted(failed), "measured_assertions": len(assertions)}
    status["receipt_sha256"] = record_hash
    return status


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True, type=Path, help="absolute lab scratch root")
    p.add_argument("--source-commit", required=True, help="independently pinned 40-character source SHA")
    args = p.parse_args()
    try:
        result = verify(args.root, args.source_commit, datetime.now(timezone.utc))
    except (OSError, ValueError, RecursionError) as exc:
        msg = "missing or unreadable prerequisite/observation" if isinstance(exc, OSError) else str(exc)
        print("result refused: " + msg, file=sys.stderr)
        return 2
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
