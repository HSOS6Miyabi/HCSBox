"""Run the exact bundle ELF readback check on synthetic, never executed images."""
import os
from pathlib import Path
import struct
import shutil
import subprocess
import sys
import tempfile

script = (Path(__file__).resolve().parents[1] / "GuestTool" / "BuildLinuxGuestPackage.sh").read_text()
start = script.index("# A malformed or wrong-architecture file")
checker = script[start:].split("<<'PY'\n", 1)[1].split("\nPY\n", 1)[0]
names = ("nanabox-guest-tool", "nanabox-guest-supervisor", "nanabox-plan9", "nanabox-guest-files")


def sample(machine, kind=2, program=1):
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    payload = b"/synthetic/ld\0" if program == 3 else b""
    header = struct.pack("<16sHHIQQQIHHHHHH", ident, kind, machine, 1, 0, 64, 0, 0, 64, 56, 1, 0, 0, 0)
    segment = struct.pack("<IIQQQQQQ", program, 4, 120, 0, 0, len(payload), len(payload), 1)
    return header + segment + payload


with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    binaries = root / "bin"
    binaries.mkdir()

    def verify(arch, image, failure=None, env=None):
        for name in names:
            (binaries / name).write_bytes(image)
        result = subprocess.run([sys.executable, "-", root, arch], input=checker, text=True,
                                capture_output=True, env=env)
        if failure:
            assert result.returncode != 0 and failure in result.stderr, result
        else:
            assert result.returncode == 0, result

    verify("amd64", sample(62))
    verify("arm64", sample(183, kind=3))
    verify("amd64", sample(183), "expected a native 64-bit ELF")
    verify("arm64", sample(62), "expected a native 64-bit ELF")
    verify("amd64", b"not ELF", "expected a native 64-bit ELF")
    with_interp = bytearray(sample(62))
    second_segment = sample(62, program=3)[64:]
    struct.pack_into('<H', with_interp, 56, 2)
    with_interp.extend(second_segment)
    struct.pack_into('<Q', with_interp, 128, 176)
    verify("amd64", with_interp, "requires an interpreter")
    verify("amd64", sample(62, program=0), "unable to verify ELF linkage metadata")
    mock = root / "mock"
    mock.mkdir()
    readelf = mock / "readelf"
    for option in ("-l", "-d"):
        real = shutil.which("readelf")
        readelf.write_text(f'#!/bin/sh\n[ "$LC_ALL" = C ] || exit 90\n[ "$1" != {option} ] || exit 91\nexec "{real}" "$@"\n')
        readelf.chmod(0o700)
        verify("amd64", sample(62), "unable to verify ELF linkage metadata",
               env=dict(os.environ, PATH=f"{mock}:{os.environ['PATH']}"))

print("Nine portable ELF architecture and metadata predicates passed")
