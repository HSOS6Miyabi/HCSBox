"""Synthetic PE readiness fixtures; never open or launch PowerShell."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
program = r'''
#include "GuestTool/GuestMaintenanceShellImage.h"
#include <algorithm>
#include <cassert>
#include <vector>
using NanaBox::GuestToolMaintenanceShell::IsX64Executable;
int main()
{
    std::vector<unsigned char> bytes(512);
    auto put = [&](std::size_t offset, unsigned value) {
        bytes.at(offset) = static_cast<unsigned char>(value);
        bytes.at(offset+1) = static_cast<unsigned char>(value >> 8);
    };
    put(0, 0x5a4d); put(60, 128); put(128, 0x4550);
    put(132, 0x8664); put(134, 3); put(148, 240);
    put(150, 0x22); put(152, 0x20b);
    auto const original = bytes;
    unsigned reads = 0;
    auto reader = [&](std::uint32_t offset, unsigned char* out, std::size_t count) {
        ++reads;
        assert(count <= 64);
        if (offset >= bytes.size() || count > bytes.size() - offset) return false;
        std::copy_n(bytes.begin() + offset, count, out);
        return true;
    };
    assert(IsX64Executable(bytes.size(), reader) && reads == 2);
    // The declared sections table must fit in the actual file.
    assert(!IsX64Executable(bytes.size()-1, reader));
    assert(!IsX64Executable(31, reader));
    assert(!IsX64Executable(140, reader));
    auto rejects = [&](std::size_t offset, unsigned number) {
        bytes = original;
        put(offset,number);
        reads=0;
        assert(!IsX64Executable(bytes.size(),reader) && reads<=2);
    };
    rejects(0,0); rejects(60,1); rejects(62,0xffff); rejects(128,0);
    rejects(132,0xaa64); rejects(132,0x14c); rejects(134,0); rejects(134,97);
    rejects(148,10); rejects(150,0x2022); rejects(150,0); rejects(152,0x10b);
    assert(!IsX64Executable(bytes.size(),[](auto,auto,auto){return false;}));
}
'''
with tempfile.TemporaryDirectory(prefix="guest-pwsh-preflight-") as directory:
    source = Path(directory) / "probe.cpp"
    binary = Path(directory) / "probe"
    source.write_text(program)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I", str(root), str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

windows = (root / "GuestTool/GuestPackageWindows.h").read_text()
protocol = (root / "GuestTool/GuestPackageProtocol.h").read_text()
view = (root / "NanaBox/GuestPackageView.h").read_text(encoding="utf-8-sig")
assert "WindowsProbe{}.Reason" in protocol
inspection, launch = windows.split("inline void LaunchGuestPackageMaintenance", 1)
assert "FILE_FLAG_OPEN_REPARSE_POINT" in inspection and "FILE_ATTRIBUTE_REPARSE_POINT" in inspection
assert "CreateProcessW(" not in inspection and "CreateProcessW(" in launch
assert launch.index("if (probe.Reason)") < launch.index("script.open") < launch.index("CreateProcessW(")
assert windows.count("GetEnvironmentVariableW(") == 1
assert 'reason == "PowerShellIncompatible"' in view
print("Windows Guest Tool PowerShell PE/read-only readiness fixtures passed")
