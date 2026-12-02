#include "GpuLinuxElfMetadata.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstring>

using NanaBox::GpuDeployment::InspectLinuxElf;
using NanaBox::GpuDeployment::LinuxElfMetadata;

namespace
{
constexpr unsigned MachineX64 = 62;
int Checks = 0;
int Failures = 0;

void Check(bool condition, char const *label)
{
    ++Checks;
    if (!condition)
    {
        ++Failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

void Put(std::vector<unsigned char> &data, std::size_t offset, std::uint64_t value, unsigned width)
{
    for (unsigned index = 0; index < width; ++index)
        data.at(offset + index) = static_cast<unsigned char>(value >> (index * 8));
}

std::vector<unsigned char> MakeElf()
{
    std::vector<unsigned char> data(0x500);
    data[0] = 0x7f; data[1] = 'E'; data[2] = 'L'; data[3] = 'F';
    data[4] = 2; data[5] = 1; data[6] = 1;
    Put(data, 16, 3, 2); Put(data, 18, MachineX64, 2); Put(data, 20, 1, 4);
    Put(data, 32, 64, 8); Put(data, 52, 64, 2); Put(data, 54, 56, 2); Put(data, 56, 2, 2);

    // PT_LOAD maps the ELF at file offset 0 to virtual address 0x400000.
    Put(data, 64, 1, 4); Put(data, 72, 0, 8); Put(data, 80, 0x400000, 8);
    Put(data, 96, data.size(), 8); Put(data, 104, data.size(), 8);
    // PT_DYNAMIC contains NEEDED, SONAME, RUNPATH and the string table tags.
    Put(data, 120, 2, 4); Put(data, 128, 0x180, 8); Put(data, 136, 0x400180, 8);
    Put(data, 152, 112, 8); Put(data, 160, 112, 8);

    std::string strings(1, '\0');
    auto appendName = [&](char const *name) { auto offset = strings.size(); strings += name; strings.push_back('\0'); return offset; };
    auto needed = appendName("libneeded.so");
    auto soname = appendName("libgpu.so.1");
    auto runpath = appendName("$ORIGIN/lib");
    auto absolute = appendName("/usr/lib/wsl/drivers/pkg/libfoo.so");
    std::copy(strings.begin(), strings.end(), data.begin() + 0x280);
    Put(data, 0x180, 1, 8); Put(data, 0x188, needed, 8);
    Put(data, 0x190, 1, 8); Put(data, 0x198, absolute, 8);
    Put(data, 0x1a0, 14, 8); Put(data, 0x1a8, soname, 8);
    Put(data, 0x1b0, 29, 8); Put(data, 0x1b8, runpath, 8);
    Put(data, 0x1c0, 5, 8); Put(data, 0x1c8, 0x400280, 8);
    Put(data, 0x1d0, 10, 8); Put(data, 0x1d8, strings.size(), 8);
    Put(data, 0x1e0, 0, 8); Put(data, 0x1e8, 0, 8);
    return data;
}

LinuxElfMetadata Parse(std::vector<unsigned char> const &data)
{
    auto read = [&](std::uint64_t offset, std::size_t count) {
        if (offset > data.size() || count > data.size() - static_cast<std::size_t>(offset))
            return std::vector<unsigned char>{};
        return std::vector<unsigned char>(data.begin() + static_cast<std::size_t>(offset),
            data.begin() + static_cast<std::size_t>(offset) + count);
    };
    return InspectLinuxElf(data.size(), MachineX64, read);
}

template <class F> bool Rejects(F &&action)
{
    try { action(); return false; }
    catch (std::runtime_error const &) { return true; }
    catch (...) { return true; }
}
}

int main(int argc, char **argv)
{
    auto firmwareRegression = [&]() {
        auto firmware = MakeElf();
        Put(firmware, 16, 1, 2); // ET_REL
        Put(firmware, 18, 243, 2); // EM_RISCV (NVIDIA GSP firmware)
        Check(!Parse(firmware).Elf, "RISC-V ET_REL firmware is not loadable amd64 ELF");

        auto unknownType = MakeElf();
        Put(unknownType, 16, 4, 2); // ET_CORE is unsupported by this userspace inventory.
        Check(Rejects([&] { (void)Parse(unknownType); }), "unknown ELF type remains invalid");
    };
    if (argc == 2 && std::strcmp(argv[1], "--firmware-regression-only") == 0)
    {
        firmwareRegression();
        std::cout << "Firmware ELF regression checks: " << Checks << " checks, " << Failures << " failures\n";
        return Failures ? 1 : 0;
    }
    auto valid = MakeElf();
    auto parsed = Parse(valid);
    Check(parsed.Elf, "valid ELF is recognized");
    Check(parsed.Needed.size() == 2 && parsed.Needed[0] == "libneeded.so" &&
        parsed.Needed[1] == "/usr/lib/wsl/drivers/pkg/libfoo.so", "DT_NEEDED names including absolute path are extracted");
    Check(parsed.Soname == "libgpu.so.1", "DT_SONAME is extracted");
    Check(parsed.SearchPaths.size() == 1 && parsed.SearchPaths[0] == "$ORIGIN/lib", "DT_RUNPATH is extracted");

    auto wrongArchitecture = valid;
    Put(wrongArchitecture, 18, 183, 2);
    Check(Rejects([&] { (void)Parse(wrongArchitecture); }), "wrong machine is rejected");

    auto badProgramOffset = valid;
    Put(badProgramOffset, 32, std::numeric_limits<std::uint64_t>::max() - 15, 8);
    Check(Rejects([&] { (void)Parse(badProgramOffset); }), "overflowing program header offset is rejected");

    auto badSegmentRange = valid;
    Put(badSegmentRange, 72, 0x4f0, 8);
    Put(badSegmentRange, 96, 0x1000, 8);
    Check(Rejects([&] { (void)Parse(badSegmentRange); }), "segment extending past file is rejected");

    auto truncatedDynamic = valid;
    Put(truncatedDynamic, 152, 81, 8);
    Check(Rejects([&] { (void)Parse(truncatedDynamic); }), "truncated or misaligned dynamic table is rejected");

    auto badStringOffset = valid;
    Put(badStringOffset, 0x188, std::numeric_limits<std::uint64_t>::max(), 8);
    Check(Rejects([&] { (void)Parse(badStringOffset); }), "out-of-range dynamic string offset is rejected");

    auto noProgramHeaders = valid;
    Put(noProgramHeaders, 56, 0, 2);
    Check(!Parse(noProgramHeaders).Elf, "ELF without program headers is not reported as loadable ELF");

    auto noLoadSegments = valid;
    Put(noLoadSegments, 64, 4, 4); // PT_NOTE
    Put(noLoadSegments, 120, 4, 4);
    Check(!Parse(noLoadSegments).Elf, "ELF without PT_LOAD segments is not reported as loadable ELF");

    firmwareRegression();

    std::cout << "Checks: " << Checks << ", failures: " << Failures << '\n';
    return Failures ? 1 : 0;
}
