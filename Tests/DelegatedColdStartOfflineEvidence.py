"""Run only the delegated cold Start portable fixtures and source checks."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

MODELS = ("ColdStartAclReceipt", "ColdStartInputPolicy", "DelegatedColdStartPathRules",
          "ManagedColdStartRecovery", "ManagedColdStartReservation", "NativeColdStartAdmission")
WIRING = ("ManagedColdStartDisabled", "ManagedColdStartPinLifetime",
          "ManagedColdStartRecoveryWiring", "ManagedColdStartWiring",
          "ManagedColdStartBlockedUi", "ManagedColdStartGateContract",
          "ManagedColdStartPersistedOff", "ManagedColdStartMatchingMutation")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--include", action="append", required=True, type=Path)
    args = parser.parse_args()
    root = args.source.resolve(strict=True)
    includes = [path.resolve(strict=True) for path in args.include]
    tests = root / "Tests"
    outcomes = []

    def run(label, command):
        result = subprocess.run(command, cwd=root, check=True, capture_output=True,
                                text=True, timeout=120)
        outcomes.append({"check": label, "output": result.stdout.strip()})

    try:
        for name in WIRING:
            run(name, [sys.executable, str(tests / (name + ".Tests.py"))])
        with tempfile.TemporaryDirectory(prefix="hcs-cold-portable-") as temp:
            for name in MODELS:
                target = str(Path(temp) / name)
                run(name + " compile",
                    ["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                     *[f"-I{path}" for path in includes],
                     str(tests / (name + ".Tests.cpp")), "-o", target])
                run(name, [target])
    except (OSError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        if getattr(error, "stderr", None):
            print(error.stderr, file=sys.stderr)
        return 1
    print(json.dumps({"kind": "PortableOnly", "nativeAcceptance": "NotRun",
                      "activationAuthorized": False, "checks": outcomes}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
