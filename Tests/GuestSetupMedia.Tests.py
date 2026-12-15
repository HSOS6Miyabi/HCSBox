"""Compile the production ZIP member reader and test with isolated synthetic archives."""

import argparse
import hashlib
import json
import pathlib
import shutil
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
    if (argc != 3 && argc != 4) return 2;
    std::ifstream stream(argv[1], std::ios::binary);
    if (!stream) return 2;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), {});
    const std::string expected(argv[2]);
    try
    {
        const auto member = NanaBox::GuestSetupMember(bytes);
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
        if args.packages:
            # Verify the exact release bytes without running the GUI or installing anything.
            setup = args.packages / "WindowsGuestSetup-x64.zip"
            maintenance = args.packages / "WindowsGuestTool-x64.zip"
            subprocess.run([binary, setup, "file", root / "GuestTool" / name], check=True)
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
