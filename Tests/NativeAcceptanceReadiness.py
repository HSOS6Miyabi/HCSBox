#!/usr/bin/env python3
"""Fail-closed completeness gate for the operator acceptance record, not live proof."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
from NativeAcceptanceResult import ASSERTIONS, verify


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--source-commit", required=True)
    args = parser.parse_args()
    try:
        report = verify(args.root, args.source_commit, datetime.now(timezone.utc))
        if set(report["cases"]) != set(ASSERTIONS):
            raise ValueError("acceptance case catalog mismatch")
        blocker = {case: row["status"] for case, row in report["cases"].items()
                   if row["status"] != "QUALIFIED"}
    except (OSError, ValueError, RecursionError, KeyError, TypeError) as exc:
        detail = str(exc) if isinstance(exc, ValueError) else "unreadable or invalid record"
        print("readiness refused: " + detail, file=sys.stderr)
        return 2
    print(json.dumps({
        "mode": "offline-record-completeness",
        "source_commit": report["source_commit"],
        "lab_id": report["lab_id"],
        "receipt_sha256": report.get("receipt_sha256"),
        "status": "INCOMPLETE" if blocker else "COMPLETE_UNAUTHENTICATED_RECORD",
        "required_cases": sorted(ASSERTIONS),
        "blocking_cases": blocker,
        "live_checks_run": 0,
        "native_acceptance_proven": False,
        "release_authorized": False,
    }, indent=2))
    return 1 if blocker else 0


if __name__ == "__main__":
    raise SystemExit(main())
