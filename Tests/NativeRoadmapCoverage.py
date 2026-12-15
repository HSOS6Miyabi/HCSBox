#!/usr/bin/env python3
"""Check full-plan evidence structure; never execute or certify native tests."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import sys
import uuid

sys.dont_write_bytecode = True
from NativeAcceptanceResult import MAX_AGE, need, read_json, schema, verify, when

CHECKPOINTS = {
    "workspace": ("ordinary-status", "delegated-start-one-shot", "delegated-stop", "owner-restart", "reopen-selection", "revocation-readback"),
    "serial": ("adoption", "paired-reconnect", "access-denial"),
    "windows-x64": ("native-bootstrap", "install", "native-online-update", "update-rollback", "uninstall"),
    "windows-arm64": ("native-bootstrap", "install", "update-rollback", "uninstall"),
    "linux-guest": ("install", "update-rollback", "uninstall", "authenticated-readback"),
    "host-ui-install": ("display-dpi", "window-lifetime", "installer-activation-recovery"),
    "checkpoint": ("storage-roundtrip", "multi-disk-failure-recovery", "guest-thaw", "lost-thaw-receipt-recovery", "restore-readback"),
    "guest-filesystem": ("activation", "revoke-access", "rename-recovery", "identity-isolation"),
    "network": ("owned-dhcp-renewal", "networkd-post-reload", "native-policy-readback", "mirrored-rebind-and-port-recovery"),
    "native-devices": ("scsi-qos", "cpu-numa", "memory", "firmware", "integration-services"),
    "gpu-devices": ("pv-linux-workload", "pv-windows-workload", "dda-workload", "device-cleanup"),
    "containers-layers": ("owned-wcow", "hosted-wcow", "layer-recovery", "ccg-provider-readback"),
    "migration-offline": ("source-inspect", "storage-set", "destination-plan", "both-hosts-clean"),
    "migration-live": ("source-and-destination", "transfer", "ownership-cutover", "cleanup"),
}
ARCH = {"windows-x64": "x64", "windows-arm64": "arm64"}


def evaluate(entries, recorded, earliest):
    need(isinstance(entries, dict) and entries.keys() <= CHECKPOINTS.keys(), "unknown roadmap case")
    result = {}
    windows_runs = set()
    for key, required in CHECKPOINTS.items():
        if key not in entries:
            result[key] = "NOT_RUN"
            continue
        item = entries[key]
        need(isinstance(item, dict), "invalid roadmap case")
        if "reason" in item:
            schema(item, "reason")
            need(item["reason"] in ("lab-unavailable", "approval-missing", "unsafe-to-proceed", "not-supported"),
                 "unknown roadmap blocker")
            result[key] = ("BLOCKED_NO_ATTEMPT" if key == "migration-live" else "BLOCKED")
            continue
        schema(item, "context checkpoints")
        context = item["context"]
        need(isinstance(context, dict), "invalid context")
        schema(context, "run_id measured_at" + (" architecture" if key in ARCH else ""))
        run = uuid.UUID(context["run_id"])
        need(run.version == 4, "use a minted run ID")
        if key in ARCH:
            need(context["architecture"] == ARCH[key] and run not in windows_runs,
                 "Windows architectures need distinct matching guest runs")
            windows_runs.add(run)
        need(earliest <= when(context["measured_at"]) <= recorded, "stale or post-record context")
        values = item["checkpoints"]
        need(isinstance(values, dict) and set(values) == set(required), "wrong roadmap checkpoint set")
        for observation in values.values():
            need(isinstance(observation, dict), "checkpoint observation missing")
            schema(observation, "observed readback")
            note = observation["readback"]
            need(type(observation["observed"]) is bool and isinstance(note, str)
                 and 0 < len(note.strip()) <= 1024 and note.isprintable(), "invalid named checkpoint readback")
        result[key] = ("RECORDED" if all(x["observed"] for x in values.values()) else "FAIL")
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", required=True, type=Path)
    p.add_argument("--source-commit", required=True)
    a = p.parse_args()
    try:
        now = datetime.now(timezone.utc)
        baseline = verify(a.root, a.source_commit, now)
        path = a.root / "acceptance-roadmap.json"
        try:
            path.lstat()
        except FileNotFoundError:
            roadmap = {key: "NOT_RUN" for key in CHECKPOINTS}
        else:
            data, _ = read_json(path, 512 * 1024)
            schema(data, "schema source_commit lab_id manifest_sha256 domain_receipt_sha256 recorded_at cases")
            need(type(data["schema"]) is int and data["schema"] == 1
                 and data["source_commit"] == a.source_commit and data["lab_id"] == baseline["lab_id"]
                 and data["manifest_sha256"] == baseline["prerequisite_manifest_sha256"]
                 and baseline.get("receipt_sha256") is not None
                 and data["domain_receipt_sha256"] == baseline["receipt_sha256"],
                 "roadmap does not bind the verified domain receipt and prerequisites")
            recorded = when(data["recorded_at"])
            need(now - MAX_AGE <= recorded <= now, "stale or future roadmap")
            roadmap = evaluate(data["cases"], recorded, now - MAX_AGE)
        domains = {k: v["status"] for k, v in baseline["cases"].items()}
        complete = all(v == "QUALIFIED" for v in domains.values()) and all(v == "RECORDED" for v in roadmap.values())
        print(json.dumps({"mode": "UNAUTHENTICATED_FULL_PLAN_RECORD", "complete": complete,
                          "native_acceptance_proven": False, "domain_cases": domains,
                          "roadmap_cases": roadmap}, indent=2))
        return 0 if complete else 1
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RecursionError):
        print("roadmap refused: invalid or mismatched acceptance record", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
