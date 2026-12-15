"""Exercise the package checker with generated archive headers, not real binaries."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile

tool = Path(__file__).with_name("VerifyPortableCiPackage.py")
sha = "1" * 40


def pe(machine):
    return b"MZ" + bytes(58) + struct.pack("<I", 64) + b"PE\0\0" + struct.pack("<H", machine)


def elf(machine):
    return b"\x7fELF\x02\x01" + bytes(12) + struct.pack("<H", machine)


with tempfile.TemporaryDirectory() as scratch:
    path = Path(scratch) / "ci.zip"
    marker = b"CI package for source " + sha.encode() + b"\r\nNot a release artifact.\r\n"
    files = {"CI-NOT-LIVE-ACCEPTED.txt": marker,
             "GuestTools/nanabox-plan9-winfsp.exe": pe(0x8664),
             "GuestTools/arm64/nanabox-plan9-winfsp.exe": pe(0xaa64),
             "GuestTools/nanabox-guest-files": elf(62),
             "GuestTools/linux-arm64/nanabox-guest-files": elf(183)}
    for arch in ("x64", "arm64"):
        for name in ("NanaBox.exe", "NanaBox.DesktopHost.exe", "resources.pri", "NanaBox.OciLayerImport.exe"):
            files[f"{arch}/{name}"] = b"fixture"

    clients = Path(scratch) / "compiled"
    for arch, machine in (("x64", 0x8664), ("arm64", 0xaa64)):
        target = clients / arch / "nanabox-plan9-winfsp.exe"
        target.parent.mkdir(parents=True)
        target.write_bytes(pe(machine))

    def check(entries, allowed):
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, content in entries.items():
                archive.writestr(name, content)
        answer = subprocess.run([sys.executable, "-B", str(tool), str(path), sha,
                                 "--client-root", str(clients)],
                                text=True, capture_output=True, timeout=5)
        assert (answer.returncode == 0) == allowed, answer

    check(files, True)
    check({**files, "GuestTools/nanabox-plan9-winfsp.exe": pe(0x8664) + b"different"}, False)
    check({**files, "GuestTools/arm64/nanabox-plan9-winfsp.exe": pe(0x8664)}, False)
    check({**files, "CI-NOT-LIVE-ACCEPTED.txt": marker.replace(sha.encode(), b"2" * 40)}, False)
    check({**files, "ci-not-live-accepted.txt": marker}, False)
    check({**files, "../out": b"escape"}, False)
    check({name: data for name, data in files.items() if name != "arm64/resources.pri"}, False)

    check({name: data for name, data in files.items() if name != "GuestTools/linux-arm64/nanabox-guest-files"}, False)
    check({**files, "GuestTools/linux-arm64/nanabox-guest-files": elf(62)}, False)

print("9 portable CI package CLI cases passed")
