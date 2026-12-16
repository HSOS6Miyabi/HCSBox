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
    const bool x64 = argc > 1 && std::string_view(argv[1]) == "--x64";
    const bool companion = argc > 1 && std::string_view(argv[1]) == "--x64-companion";
    if (arm64 || x64 || companion) { --argc; ++argv; }
    if (argc != 3 && argc != 4) return 2;
    std::ifstream stream(argv[1], std::ios::binary);
    if (!stream) return 2;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), {});
    const std::string expected(argv[2]);
    try
    {
        const auto member = arm64 ? NanaBox::GuestArm64SetupMember(bytes)
                                  : x64 || companion ? NanaBox::GuestX64SetupMember(bytes, companion) : NanaBox::GuestSetupMember(bytes);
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


def pe_resources(image, machine, ids):
    """Verify executable architecture and read the exact RCDATA leaves as bytes."""
    def take(offset, size):
        if offset < 0 or size < 0 or offset + size > len(image):
            raise ValueError("truncated PE")
        return image[offset:offset + size]

    def read(fmt, offset):
        return struct.unpack("<" + fmt, take(offset, struct.calcsize("<" + fmt)))

    if take(0, 2) != b"MZ":
        raise ValueError("missing DOS signature")
    pe, = read("I", 60)
    signature, actual, count, _, _, _, optional, characteristics = read("IHHIIIHH", pe)
    opt = pe + 24
    if (signature != 0x4550 or actual != machine or not 0 < count <= 96 or optional < 136
            or not characteristics & 2 or characteristics & 0x2000 or read("H", opt)[0] != 0x20b
            or (ids and read("I", opt + 108)[0] < 3)):
        raise ValueError("unexpected setup executable architecture or PE header")
    if not ids:
        return {}
    root, extent = read("II", opt + 128)
    sections = [read("IIII", opt + optional + 40 * i + 8) for i in range(count)]

    def mapped(rva, size):
        locations = [raw + rva - start for _, start, length, raw in sections
                     if start <= rva and rva - start + size <= length]
        if len(locations) != 1:
            raise ValueError("unmapped or ambiguous resource RVA")
        return take(locations[0], size)

    if not root or extent < 16:
        raise ValueError("missing resources")
    directory = mapped(root, extent)

    def directory_entries(relative):
        if relative % 4 or relative + 16 > extent:
            raise ValueError("invalid resource directory")
        named, numbered = struct.unpack_from("<HH", directory, relative + 12)
        if relative + 16 + 8 * (named + numbered) > extent:
            raise ValueError("truncated resource entries")
        return [struct.unpack_from("<II", directory, relative + 16 + 8 * i)
                for i in range(named + numbered)]

    def child(relative, key):
        links = [value for name, value in directory_entries(relative) if name == key]
        if len(links) != 1 or not links[0] & 0x80000000:
            raise ValueError("missing or ambiguous resource directory child")
        return links[0] & 0x7fffffff

    rcdata = child(0, 10)
    result = {}
    for resource_id in ids:
        leaves = directory_entries(child(rcdata, resource_id))
        if len(leaves) != 1 or leaves[0][0] > 0xffff:
            raise ValueError("ambiguous resource language")
        _, leaf = leaves[0]
        if leaf % 4 or leaf + 16 > extent:
            raise ValueError("invalid resource leaf")
        rva, size, _, reserved = struct.unpack_from("<IIII", directory, leaf)
        if not size or reserved:
            raise ValueError("invalid resource payload")
        result[resource_id] = mapped(rva, size)
    return result


def verify_setup_payload(image, machine, core, uninstall):
    if pe_resources(image, machine, (101, 102)) != {101: core, 102: uninstall}:
        raise ValueError("setup embeds a different core service or uninstall script")
    pe_resources(core, machine, ())  # See core machine even if the expected build file was swapped.


def fixture_pe(machine, core=b"core", uninstall=b"script"):
    image = bytearray(1024)
    image[:2] = b"MZ"
    struct.pack_into("<I", image, 60, 64)
    struct.pack_into("<IHHIIIHH", image, 64, 0x4550, machine, 1, 0, 0, 0, 240, 2)
    struct.pack_into("<H", image, 88, 0x20b)
    struct.pack_into("<I", image, 88 + 108, 16)
    struct.pack_into("<II", image, 88 + 128, 0x1000, 512)
    struct.pack_into("<IIII", image, 88 + 240 + 8, 512, 0x1000, 512, 512)
    for offset, entries in [(0, [(10, 0x80000020)]),
                            (32, [(101, 0x80000048), (102, 0x80000060)]),
                            (72, [(1033, 120)]), (96, [(1033, 136)])]:
        struct.pack_into("<H", image, 512 + offset + 14, len(entries))
        for i, entry in enumerate(entries):
            struct.pack_into("<II", image, 512 + offset + 16 + 8 * i, *entry)
    # PE core fixture only needs a valid header and no resources; launchers
    # can span additional raw bytes beyond the resource directory itself.
    struct.pack_into("<IIII", image, 88 + 240 + 8, 256 + len(core) + len(uninstall),
                     0x1000, max(512, 256 + len(core) + len(uninstall)), 512)
    struct.pack_into("<IIII", image, 512 + 120, 0x1100, len(core), 0, 0)
    struct.pack_into("<IIII", image, 512 + 136, 0x1100 + len(core), len(uninstall), 0, 0)
    image[768:768 + len(core) + len(uninstall)] = core + uninstall
    return bytes(image)


def verify_resource_reader():
    image = fixture_pe(0xaa64)
    assert pe_resources(image, 0xaa64, (101, 102)) == {101: b"core", 102: b"script"}
    for machine, candidate in [(0x8664, image), (0xaa64, image[:-1])]:
        try:
            pe_resources(candidate, machine, (101, 102))
        except ValueError:
            pass
        else:
            raise AssertionError("wrong architecture or truncated section accepted")



PACKAGE_PAYLOAD = {
    "InstallWindowsGuest.ps1", "UninstallWindowsGuest.ps1", "nanabox-guest-tool.exe",
    "nanabox-gpu.exe", "InstallWindowsGpuTool.ps1", "UninstallWindowsGpuTool.ps1", "README.md",
}
SETUP = "HCSBoxGuestToolSetup.exe"
CORE = "nanabox-guest-tool.exe"
X64_SETUP_MEMBERS = PACKAGE_PAYLOAD | {SETUP, "arm64/" + SETUP, "arm64/" + CORE}


def verify_x64_setup_bundle(package, expected):
    """Verify both marketed architectures in the compatibility download."""
    if (len(package.namelist()) != len(X64_SETUP_MEMBERS)
            or set(package.namelist()) != X64_SETUP_MEMBERS
            or package.namelist()[0] != SETUP
            or package.getinfo(SETUP).compress_type != zipfile.ZIP_STORED):
        raise ValueError("unexpected x64 setup archive layout")
    for member in X64_SETUP_MEMBERS:
        if package.read(member) != expected[member]:
            raise ValueError(f"x64 setup archive member differs from build input: {member}")
    uninstall = package.read("UninstallWindowsGuest.ps1")
    for prefix, machine in [("", 0x8664), ("arm64/", 0xaa64)]:
        verify_setup_payload(package.read(prefix + SETUP), machine,
                             package.read(prefix + CORE), uninstall)


def verify_bundle_fixture():
    import io


    members = {key: key.encode() for key in X64_SETUP_MEMBERS}
    script = members["UninstallWindowsGuest.ps1"]
    for prefix, machine in [("", 0x8664), ("arm64/", 0xaa64)]:
        members[prefix + CORE] = fixture_pe(machine)
        members[prefix + SETUP] = fixture_pe(machine, members[prefix + CORE], script)

    def check_archive(changed, *, expected=None, method=zipfile.ZIP_STORED, launcher_first=True):
        buffer = io.BytesIO()
        names = sorted(changed.keys() - {SETUP})
        names = [SETUP] + names if launcher_first else names + [SETUP]
        with zipfile.ZipFile(buffer, "w") as archive:
            for key in names:
                archive.writestr(key, changed[key], compress_type=method)
        with zipfile.ZipFile(buffer) as archive:
            verify_x64_setup_bundle(archive, members if expected is None else expected)

    check_archive(members)
    nested = "arm64/" + SETUP
    wrong_machine = dict(members, **{nested: fixture_pe(0x8664, members["arm64/" + CORE], script)})
    stale_script = dict(members, **{nested: fixture_pe(0xaa64, members["arm64/" + CORE], b"old script")})
    for changed, options in [
        (wrong_machine, {"expected": wrong_machine}),
        (stale_script, {"expected": stale_script}),
        ({key: value for key, value in members.items() if key != "arm64/" + CORE}, {}),
        (dict(members, **{"arm64/" + SETUP: members[SETUP]}), {}),
        (dict(members, **{"unexpected.txt": b"extra"}), {}),
        (members, {"method": zipfile.ZIP_DEFLATED}),
        (members, {"launcher_first": False}),
    ]:
        try:
            check_archive(changed, **options)
        except ValueError:
            pass
        else:
            raise AssertionError("bad x64 setup archive accepted")


def main():
    verify_resource_reader()
    verify_bundle_fixture()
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

        source_x64 = work / "synthetic-x64.exe"
        source_x64.write_bytes(arm_pe(0x8664))
        arm_zip(source_x64.read_bytes(), other=True)
        subprocess.run([binary, "--x64", archive, "file", source_x64], check=True)
        subprocess.run([binary, "--x64-companion", archive, "invalid"], check=True)
        for script, script_body, expected in [
            ("InstallWindowsGuest.ps1", "installer", "file"),
            ("nested/InstallWindowsGuest.ps1", "installer", "invalid"),
            ("InstallWindowsGuest.ps1", "", "invalid"),
        ]:
            arm_zip(source_x64.read_bytes())
            with zipfile.ZipFile(archive, "a") as package:
                package.writestr(script, script_body, compress_type=zipfile.ZIP_DEFLATED)
            command = [binary, "--x64-companion", archive, expected]
            subprocess.run(command + ([source_x64] if expected == "file" else []), check=True)
        # A seekable packager's script record must agree with its local header.
        # Use a tiny ordinary ZIP and model a partially written metadata record.
        arm_zip(source_x64.read_bytes())
        with zipfile.ZipFile(archive, "a") as package:
            package.writestr("InstallWindowsGuest.ps1", "installer", compress_type=zipfile.ZIP_STORED)
            local = package.getinfo("InstallWindowsGuest.ps1").header_offset
        subprocess.run([binary, "--x64-companion", archive, "file", source_x64], check=True)
        inconsistent = bytearray(archive.read_bytes())
        struct.pack_into("<I", inconsistent, local + 22, 1)
        archive.write_bytes(inconsistent)
        subprocess.run([binary, "--x64-companion", archive, "invalid"], check=True)
        subprocess.run([binary, "--x64", archive, "file", source_x64], check=True)
        for duplicate in ("nested/installwindowsguest.ps1", "INSTALLWINDOWSGUEST.PS1"):
            arm_zip(source_x64.read_bytes())
            with zipfile.ZipFile(archive, "a") as package:
                package.writestr("InstallWindowsGuest.ps1", "installer")
                package.writestr(duplicate, "second installer")
            subprocess.run([binary, "--x64-companion", archive, "invalid"], check=True)
            subprocess.run([binary, "--x64", archive, "file", source_x64], check=True)
        for wrong in (arm_pe(), arm_pe(0x8664, characteristics=0x2002),
                      arm_pe(0x8664)[:89], b"not an executable"):
            arm_zip(wrong)
            subprocess.run([binary, "--x64", archive, "invalid"], check=True)
        make([])
        subprocess.run([binary, "--x64", archive, "absent"], check=True)
        arm_zip(source_x64.read_bytes())
        subprocess.run([binary, "--arm64", archive, "invalid"], check=True)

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
            subprocess.run([binary, "--x64-companion", setup, "file", root / "GuestTool" / name], check=True)
            arm_setup = args.packages / "WindowsGuestSetup-arm64.zip"
            subprocess.run([binary, "--arm64", arm_setup, "file",
                            root / "GuestTool" / "arm64" / name], check=True)
            inputs = root / "GuestTool"
            expected_bundle = {member: (inputs / member).read_bytes() for member in X64_SETUP_MEMBERS}
            with zipfile.ZipFile(setup) as package:
                verify_x64_setup_bundle(package, expected_bundle)
            with zipfile.ZipFile(arm_setup) as package:
                assert package.namelist() == [name] and package.getinfo(name).compress_type == zipfile.ZIP_STORED
                verify_setup_payload(package.read(name), 0xaa64, expected_bundle["arm64/" + CORE],
                                     expected_bundle["UninstallWindowsGuest.ps1"])
            subprocess.run([binary, maintenance, "absent"], check=True)
            expected = PACKAGE_PAYLOAD.copy()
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
