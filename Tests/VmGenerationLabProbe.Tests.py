"""Portable, synthetic comparison tests. Never call a Windows device."""
import pathlib
import shutil
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parent
with tempfile.TemporaryDirectory() as work:
    probe = pathlib.Path(work) / "probe"
    compiler = shutil.which("c++")
    if not compiler:
        raise RuntimeError("A portable C++17 compiler is required")
    subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic",
                    str(root / "VmGenerationLabProbe.cpp"), "-o", str(probe)], check=True)
    rt, a, b, c = (f"{n:032x}" for n in range(1, 5))
    baseline = [rt, a, rt, a]
    for args, code in [
        (baseline + [rt, b, rt, c], 0), (baseline + [rt, a], 1), (baseline + [rt, b, rt, a], 1),
        (baseline + [rt, b, rt, b], 1), (baseline + [rt, "0"*32], 1), (baseline + [rt, "ab"], 1),
        (baseline + [rt, "!"*32], 1), (baseline + [c, b], 1), ([rt, a, rt, b, rt, c], 1),
        (baseline, 2),
    ]:
        result = subprocess.run([probe, "--compare-lab", *args], capture_output=True)
        assert result.returncode == code, (args, result.returncode, result.stderr)
print("PASS: VM generation lab comparison fixtures")
