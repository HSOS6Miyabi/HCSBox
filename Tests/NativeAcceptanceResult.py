#!/usr/bin/env python3
"""Offline structure/integrity check for operator-recorded native acceptance results."""
import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import json
from pathlib import Path
import re
import sys
import uuid

# Status-only invocations must not populate a checkout or lab with bytecode.
sys.dont_write_bytecode = True

from NativeAcceptancePreflight import checked_plan, GATES, HOST_CASE, need, physical, unique_pairs

WORKER_CONTINUITY = "old-worker-identity-retained"
ASSERTIONS = {
    HOST_CASE: (
        "trusted-package-and-installer-readback", "owned-disposable-scm-scope",
        "new-shortcuts-and-registration-readback", WORKER_CONTINUITY,
        "failed-cutover-kept-prior-activation", "owned-cleanup"),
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


def worker_identity(response, lab):
    need(isinstance(response, dict) and type(response.get("Success")) is bool,
         "invalid native worker response")
    if not response["Success"]:
        return None
    need(response.get("Name") == f"HCSBoxAcceptance-{lab}-windows_vm",
         "worker readback does not name the minted lab VM")
    state = response.get("State")
    need(isinstance(state, str) and state in {"Running", "Paused", "Stopping", "Stopped", "TemplateTransition"},
         "invalid native worker state")
    if state != "Running":
        return None
    identity = response.get("RuntimeId")
    need(isinstance(identity, str), "invalid native runtime ID")
    if identity.startswith("{") and identity.endswith("}"):
        identity = identity[1:-1]
    need(re.fullmatch(r"[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}", identity)
         and uuid.UUID(identity).int != 0, "invalid native runtime ID")
    instance = [identity.lower()]
    for key, limit in (("ProcessId", (1 << 32) - 1), ("ProcessCreationTime", (1 << 64) - 1),
                       ("Generation", (1 << 64) - 1)):
        value = response.get(key)
        need(type(value) is int and 0 < value <= limit, "invalid native runtime identity readback")
        instance.append(value)
    return tuple(instance)


def verify_worker_continuity(root, references, expected_source, lab, manifest_hash, now, measured):
    need(isinstance(references, dict) and references.keys() == {"before", "after"},
         "expected exact paired worker readback digests")
    times, instances = [], []
    for capture in ("before", "after"):
        expected = references[capture]
        need(isinstance(expected, str) and re.fullmatch(r"[0-9a-f]{64}", expected),
             "expected an exact worker readback SHA-256")
        readback, actual = read_json(root / "evidence" / HOST_CASE / f"worker-{capture}.json", limit=262144)
        need(actual == expected, "native worker readback digest mismatch")
        schema(readback, "schema source_commit lab_id manifest_sha256 capture captured_at response")
        need(type(readback["schema"]) is int and readback["schema"] == 1
             and readback["source_commit"] == expected_source and readback["lab_id"] == lab
             and readback["manifest_sha256"] == manifest_hash and readback["capture"] == capture,
             "worker readback does not bind this source, lab, manifest and stage")
        stamp = when(readback["captured_at"])
        need(now - MAX_AGE <= stamp <= measured, "stale or post-measurement worker readback")
        times.append(stamp)
        instances.append(worker_identity(readback["response"], lab))
    need(times[0] < times[1], "worker readbacks must be ordered before and after cutover")
    return instances[0] is not None and instances[0] == instances[1]


def verify(root, expected_source, now):
    need(bool(re.fullmatch(r"[0-9a-f]{40}", expected_source)), "pin the exact expected source SHA")
    need(".." not in root.parts, "parent traversal in root")
    manifest = root / "acceptance.json"
    _, manifest_hash = read_json(manifest)
    plan = checked_plan(root, expected_source)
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
            worker_continuity = case == HOST_CASE and name == WORKER_CONTINUITY
            schema(observation, "schema source_commit lab_id manifest_sha256 case assertion observed measured_at measurement"
                   + (" worker_status_sha256" if worker_continuity else ""))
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
            consistent = not worker_continuity or verify_worker_continuity(
                root, observation["worker_status_sha256"], expected_source, lab, manifest_hash, now, measured)
            if not observation["observed"] or not consistent:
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
