"""Compile the production ZIP member reader and test with isolated synthetic archives."""

import argparse
import hashlib
import json
import pathlib
import shutil
import struct
import subprocess
import tempfile
import warnings
import zipfile


SOURCE = r"""
#include "GuestSetupMedia.h"
#include <climits>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
    const bool arm64 = argc > 1 && std::string_view(argv[1]) == "--arm64";
    if (arm64) { --argc; ++argv; }
    if (argc != 3 && argc != 4) return 2;
    std::ifstream stream(argv[1], std::ios::binary);
    if (!stream) return 2;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), {});
    const std::string expected(argv[2]);
    try
    {
        const auto member = arm64 ? NanaBox::GuestArm64SetupMember(bytes)
                                  : NanaBox::GuestSetupMember(bytes);
        if (member.empty()) return expected == "absent" ? 0 : 1;
        const std::string payload(member.begin(), member.end());
        if (argc == 4) {
            std::ifstream original(argv[3], std::ios::binary);
            if (!original) return 2;
            const std::string binary((std::istreambuf_iterator<char>(original)), {});
            return binary == payload ? 0 : 1;
        }
        return payload == expected ? 0 : 1;
    }
    catch (std::invalid_argument const&)
    {
        return expected == "invalid" ? 0 : 1;
    }
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--packages", type=pathlib.Path, help="Check packaged launchers and compatibility with existing guests")
    args = parser.parse_args()
    root = pathlib.Path(__file__).resolve().parents[1]
    name = "HCSBoxGuestToolSetup.exe"
    payload = "synthetic PE body for test"
    with tempfile.TemporaryDirectory(prefix="guest-setup-media-") as work:
        work = pathlib.Path(work)
        source = work / "fixture.cpp"
        binary = work / "fixture.exe"
        source.write_text(SOURCE, encoding="utf-8")
        msvc = shutil.which("cl.exe") or shutil.which("cl")
        gnu = shutil.which("g++")
        if msvc:
            command = [msvc, "/nologo", "/std:c++20", "/EHsc", "/W4", "/WX",
                       f"/I{root / 'NanaBox'}", str(source), f"/Fe:{binary}"]
        elif gnu:
            command = [gnu, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                       "-I", str(root / "NanaBox"), str(source), "-o", str(binary)]
        else:
            raise RuntimeError("A C++20 compiler is required")
        subprocess.run(command, cwd=work, check=True)
        archive = work / "fixture.zip"

        def check(expected):
            subprocess.run([binary, archive, expected], check=True)

        def make(entries, comment=b""):
            with zipfile.ZipFile(archive, "w") as handle:
                handle.comment = comment
                handle.writestr("GuestTool.exe", "legacy body", compress_type=zipfile.ZIP_DEFLATED)
                for member, method in entries:
                    handle.writestr(member, payload, compress_type=method)

        make([(name, zipfile.ZIP_STORED)], comment=b"release comment")
        check(payload)
        valid = archive.read_bytes()
        make([])
        check("absent")
        make([("directory/" + name, zipfile.ZIP_STORED)])
        check("absent")
        make([(name, zipfile.ZIP_DEFLATED)])
        check("invalid")
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            make([(name, zipfile.ZIP_STORED)] * 2)
        check("invalid")
        archive.write_bytes(valid[:-23])
        check("invalid")
        archive.write_bytes(valid.replace(payload.encode(), b"X" * len(payload)))
        check("invalid")
        archive.write_bytes(valid.replace(name.encode(), b"X" + name.encode()[1:], 1))
        check("invalid")
        def arm_zip(body, *, other=False, member=name, method=zipfile.ZIP_STORED):
            with zipfile.ZipFile(archive, "w") as handle:
                handle.writestr(member, body, compress_type=method)
                if other:
                    handle.writestr("arm64/" + name, body)

        def arm_pe(machine=0xaa64, characteristics=2):
            dos = bytearray(64 + 24 + 112)
            struct.pack_into("<HI", dos, 0, 0x5a4d, 0)
            struct.pack_into("<I", dos, 60, 64)
            struct.pack_into("<IH", dos, 64, 0x4550, machine)
            struct.pack_into("<HHH", dos, 84, 112, characteristics, 0x20b)
            return dos

        source_pe = work / "synthetic-arm64.exe"
        source_pe.write_bytes(arm_pe())
        arm_zip(source_pe.read_bytes())
        subprocess.run([binary, "--arm64", archive, "file", source_pe], check=True)
        for body, kwargs in [
            (arm_pe(0x8664), {}), (arm_pe(characteristics=0x2002), {}), (arm_pe()[:89], {}),
            (arm_pe(), {"other": True}), (arm_pe(), {"member": "arm64/" + name}),
            (arm_pe(), {"method": zipfile.ZIP_DEFLATED}),
        ]:
            arm_zip(body, **kwargs)
            subprocess.run([binary, "--arm64", archive, "invalid"], check=True)

        if args.packages:
            # Verify the exact release bytes without running the GUI or installing anything.
            setup = args.packages / "WindowsGuestSetup-x64.zip"
            maintenance = args.packages / "WindowsGuestTool-x64.zip"
            subprocess.run([binary, setup, "file", root / "GuestTool" / name], check=True)
            arm_setup = args.packages / "WindowsGuestSetup-arm64.zip"
            subprocess.run([binary, "--arm64", arm_setup, "file",
                            root / "GuestTool" / "arm64" / name], check=True)
            with zipfile.ZipFile(arm_setup) as package:
                assert package.namelist() == [name] and package.getinfo(name).compress_type == zipfile.ZIP_STORED
            subprocess.run([binary, maintenance, "absent"], check=True)
            expected = {"InstallWindowsGuest.ps1", "UninstallWindowsGuest.ps1", "nanabox-guest-tool.exe",
                        "nanabox-gpu.exe", "InstallWindowsGpuTool.ps1", "UninstallWindowsGpuTool.ps1", "README.md"}
            with zipfile.ZipFile(maintenance) as package:
                assert len(package.namelist()) == 8 and set(package.namelist()) == expected | {"package.json"}
                manifest = json.loads(package.read("package.json"))
                assert manifest["Version"] == 1 and manifest["Architecture"] == "x64"
                assert manifest["Package"] == "WindowsGuestTool-x64" and len(manifest["Files"]) == 7
                for item in manifest["Files"]:
                    expected.remove(item["Name"])
                    data = package.read(item["Name"])
                    assert len(data) == item["Size"] and hashlib.sha256(data).hexdigest() == item["SHA256"]
                assert not expected
        print("PASS: Guest Tool setup ZIP member fixtures")


if __name__ == "__main__":
    main()
