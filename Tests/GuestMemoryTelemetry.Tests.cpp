// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Exercises the production guest memory telemetry API on the current platform.
#include "../GuestTool/GuestMemoryTelemetry.h"

#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
    int Cases = 0;
    int Failures = 0;

    void Check(bool Condition, char const* Label)
    {
        ++Cases;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Label << '\n';
    }

#ifndef _WIN32
    bool RejectsMeminfo(std::string const& Value)
    {
        try { (void)NanaBox::GuestMemoryTelemetry::ReadMeminfoBytes(Value); }
        catch (std::runtime_error const&) { return true; }
        return false;
    }

    bool ProcMeminfoHasAvailable()
    {
        std::ifstream Input("/proc/meminfo");
        std::string Line;
        while (std::getline(Input, Line))
            if (Line.compare(0, 12, "MemAvailable:") == 0) return true;
        return false;
    }

    bool SysfsBlockSizeAvailable()
    {
        std::ifstream Input("/sys/devices/system/memory/block_size_bytes");
        return static_cast<bool>(Input);
    }

    bool IsValidHotAddGranularity(std::uint64_t Bytes)
    {
        return Bytes == 0 || (Bytes >= (2ull << 20) && Bytes <= (16ull << 40) &&
            (Bytes & (Bytes - 1)) == 0);
    }
#else
    bool IsCanonicalBootId(std::string const& Value)
    {
        if (Value.size() != 36) return false;
        for (std::size_t Index = 0; Index < Value.size(); ++Index)
        {
            if (Index == 8 || Index == 13 || Index == 18 || Index == 23)
            {
                if (Value[Index] != '-') return false;
            }
            else if (!std::isxdigit(static_cast<unsigned char>(Value[Index]))) return false;
        }
        return true;
    }
#endif
}

int main()
{
#ifdef _WIN32
    auto Sample = NanaBox::GuestMemoryTelemetry::Query();
    Check(Sample.TotalBytes > 0, "Windows reports nonzero physical memory");
    Check(Sample.AvailableBytes <= Sample.TotalBytes, "Windows available memory does not exceed total memory");
    Check(IsCanonicalBootId(Sample.BootId), "Windows reports a canonical boot identifier");
    Check(Sample.HotAddGranularityBytes == 0, "Windows telemetry reports no Linux hot-add granularity");
#else
    using NanaBox::GuestMemoryTelemetry::ReadMeminfoBytes;
    Check(ReadMeminfoBytes("  123  kB") == 123ull * 1024, "Linux kB values parse to bytes");
    Check(ReadMeminfoBytes("0 kB") == 0, "Linux parser accepts zero as a parsed value");
    for (auto const* Value : {"", "   ", "1", "1 kB junk", "1 MB", "-1 kB", "+1 kB",
            "1.0 kB", "18446744073709551615 kB", "1x kB", "1\tkB  "})
        Check(RejectsMeminfo(Value), "Linux parser rejects malformed units and overflow");

    if (!ProcMeminfoHasAvailable())
    {
        std::cout << "UNSUPPORTED: live Linux Query requires MemAvailable in /proc/meminfo; this kernel does not expose it.\n";
    }
    else
    {
        auto Sample = NanaBox::GuestMemoryTelemetry::Query();
        Check(Sample.TotalBytes > 0, "Linux reports nonzero physical memory");
        Check(Sample.AvailableBytes <= Sample.TotalBytes, "Linux available memory does not exceed total memory");
        Check(Sample.BootId.size() == 36, "Linux reports a 36-character boot identifier");
        Check(IsValidHotAddGranularity(Sample.HotAddGranularityBytes),
            "Linux reports zero or a valid power-of-two hot-add granularity");
    }

    if (!SysfsBlockSizeAvailable())
        std::cout << "UNSUPPORTED: live hot-add granularity read requires /sys/devices/system/memory/block_size_bytes.\n";
    else
    {
        auto Granularity = NanaBox::GuestMemoryTelemetry::ReadHotAddGranularity();
        Check(Granularity >= (2ull << 20) && Granularity <= (16ull << 40) &&
            (Granularity & (Granularity - 1)) == 0,
            "Linux parses the current hexadecimal sysfs hot-add granularity");
    }
#endif
    std::cout << Cases << " guest memory telemetry checks; " << Failures << " failed\n";
    return Failures ? 1 : 0;
}
