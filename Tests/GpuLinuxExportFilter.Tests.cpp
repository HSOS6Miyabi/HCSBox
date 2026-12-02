#include <Windows.h>
#include "GpuDriverPackageExporter.h"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using NanaBox::GpuDeployment::IsExportableLinuxElf;

namespace
{
int Failures = 0;
void Check(bool condition, char const *name)
{
    if (!condition)
    {
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }
}
void Put(std::vector<unsigned char> &data, std::size_t offset, std::uint64_t value, unsigned width)
{
    for (unsigned index = 0; index < width; ++index)
        data.at(offset + index) = static_cast<unsigned char>(value >> (8 * index));
}
std::vector<unsigned char> Elf(unsigned type = 3, unsigned machine = 62, unsigned segment = 1)
{
    std::vector<unsigned char> data(0x200);
    data[0] = 0x7f; data[1] = 'E'; data[2] = 'L'; data[3] = 'F';
    data[4] = 2; data[5] = 1; data[6] = 1;
    Put(data, 16, type, 2); Put(data, 18, machine, 2); Put(data, 20, 1, 4);
    Put(data, 32, 64, 8); Put(data, 52, 64, 2); Put(data, 54, 56, 2); Put(data, 56, 1, 2);
    Put(data, 64, segment, 4); Put(data, 72, 0, 8); Put(data, 80, 0x400000, 8);
    Put(data, 96, data.size(), 8); Put(data, 104, data.size(), 8);
    return data;
}
auto Reader(std::vector<unsigned char> const &data)
{
    return [&data](std::uint64_t offset, std::size_t count) {
        if (offset > data.size() || count > data.size() - static_cast<std::size_t>(offset))
            return std::vector<unsigned char>{};
        return std::vector<unsigned char>(data.begin() + static_cast<std::size_t>(offset),
            data.begin() + static_cast<std::size_t>(offset + count));
    };
}
template <class F> bool Throws(F &&action)
{
    try { action(); return false; }
    catch (...) { return true; }
}
}

int main(int argc, char **argv)
{
    bool regressionOnly = argc == 2 && std::string(argv[1]) == "--firmware-regression-only";
    int checks = 0;
    auto etRelFirmware = Elf(1, 243); // NVIDIA GSP firmware: RISC-V ET_REL.
    Check(!IsExportableLinuxElf(etRelFirmware.size(), "amd64", Reader(etRelFirmware)),
        "RISC-V ET_REL firmware is excluded before host architecture validation");
    ++checks;

    auto wrongArchLoadable = Elf(3, 183);
    bool badArchitecture = false;
    try { (void)IsExportableLinuxElf(wrongArchLoadable.size(), "amd64", Reader(wrongArchLoadable)); }
    catch (winrt::hresult_error const &error)
    {
        badArchitecture = error.code() == HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
    }
    Check(badArchitecture, "loadable ELF with another machine reports ERROR_BAD_EXE_FORMAT");
    ++checks;

    auto unknownType = Elf(4, 62);
    bool invalidType = false;
    try { (void)IsExportableLinuxElf(unknownType.size(), "amd64", Reader(unknownType)); }
    catch (std::runtime_error const &) { invalidType = true; }
    Check(invalidType, "unknown ELF type remains invalid");
    ++checks;

    if (!regressionOnly)
    {
        auto noLoad = Elf(3, 62, 4);
        Check(!IsExportableLinuxElf(noLoad.size(), "amd64", Reader(noLoad)),
            "ELF without PT_LOAD is excluded");
        ++checks;
        auto valid = Elf(3, 62);
        Check(IsExportableLinuxElf(valid.size(), "amd64", Reader(valid)),
            "loadable amd64 ELF is included");
        ++checks;
    }
    std::cout << "Linux export-filter checks: " << checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
