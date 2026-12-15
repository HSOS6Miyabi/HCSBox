#!/usr/bin/env python3
"""Separate HCS creation declarations from unverified offline Guest Tool readback."""
import argparse
import json
from pathlib import Path
import sys
import uuid

SERVICES = ("Heartbeat", "Shutdown", "Timesync", "KvpExchange")


def distinct(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON member")
        result[key] = value
    return result


def load(path):
    if not path.is_file():
        raise ValueError("expected a regular JSON input")
    with path.open("rb") as stream:
        raw = stream.read(2 * 1024 * 1024 + 1)
    if len(raw) > 2 * 1024 * 1024:
        raise ValueError("input exceeds size limit")
    value = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=distinct)
    if not isinstance(value, dict):
        raise ValueError("expected JSON object")
    return value


def typed_kvp(settings):
    if not isinstance(settings, dict):
        raise ValueError("invalid KVP configuration")
    total = 0

    def text(value, empty=False):
        nonlocal total
        if not isinstance(value, str) or "\0" in value or (not empty and not value):
            raise ValueError("invalid KVP text")
        size = len(value.encode("utf-8"))
        total += size
        if size > 65536 or total > 1024 * 1024:
            raise ValueError("oversize KVP text")

    for key, value in settings.items():
        if key == "EnableHostOSInfoKvpItems" and value in ("Default", "Enabled", "Disabled"):
            continue
        if key == "EntriesToBeAdded" and isinstance(value, dict) and len(value) <= 4096:
            for name, entry in value.items():
                text(name)
                text(entry, empty=True)
        elif key == "EntriesToBeRemoved" and isinstance(value, list) and len(value) <= 4096:
            for name in value:
                text(name)
        else:
            raise ValueError("invalid typed KVP setting")


def identity(value):
    if not isinstance(value, str):
        raise ValueError("expected runtime ID")
    value = uuid.UUID(value)
    if not value.int:
        raise ValueError("zero runtime ID")
    return value


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--config", required=True, type=Path)
    cli.add_argument("--heartbeat-report", type=Path)
    cli.add_argument("--expected-runtime-id")
    args = cli.parse_args()
    try:
        cfg = load(args.config).get("NanaBox")
        if not isinstance(cfg, dict) or cfg.get("Type") != "VirtualMachine":
            raise ValueError("expected NanaBox virtual-machine configuration")
        configured = "HcsGuestServices" in cfg
        raw = cfg.get("HcsGuestServices", {})
        if (not isinstance(raw, dict) or set(raw) - (set(SERVICES) | {"KvpSettings"})
                or any(type(raw.get(s, False)) is not bool for s in SERVICES)):
            raise ValueError("invalid typed HCS service declarations")
        typed_kvp(raw.get("KvpSettings", {}))
        agent = "NOT_QUERIED"
        if bool(args.heartbeat_report) != bool(args.expected_runtime_id):
            raise ValueError("heartbeat report and expected runtime ID must be paired")
        if args.heartbeat_report:
            report = load(args.heartbeat_report)
            if (type(report.get("Version")) is not int or report["Version"] != 1
                    or report.get("Success") is not True
                    or report.get("Resource") != "heartbeat"
                    or report.get("RuntimeEpochVerified") is not True
                    or report.get("ReadOnlyGuestQuery") is not True
                    or identity(report.get("RuntimeId")) != identity(args.expected_runtime_id)):
                raise ValueError("heartbeat report did not bind to the expected runtime")
            data = report.get("Data")
            if (not isinstance(data, dict) or data.get("NativeGuestTool") is not True
                    or data.get("Alive") is not True or type(data.get("ProtocolVersion")) is not int
                    or data["ProtocolVersion"] != 1 or type(data.get("ServiceUptimeSeconds")) is not int
                    or data["ServiceUptimeSeconds"] < 0):
                raise ValueError("not a successful Guest Tool heartbeat observation")
            agent = "REPORTED_ALIVE"
        print(json.dumps({
            "mode": "OFFLINE_PROJECTION", "live_checks_run": 0, "input_origin_authenticated": False,
            "guest_tool_heartbeat": agent,
            "native_hcs_services": {
                s: {"creation": ("DECLARED" if raw.get(s) else "OMITTED") if configured else "UNSPECIFIED",
                    "operational_state": "NOT_QUERYABLE_BY_THIS_EVIDENCE"}
                for s in SERVICES
            },
        }, indent=2))
    except (OSError, ValueError, RecursionError):
        print("invalid configuration or mismatched heartbeat evidence", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
