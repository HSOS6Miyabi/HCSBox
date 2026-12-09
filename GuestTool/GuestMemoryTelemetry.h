// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <cstdio>
#else
#include <charconv>
#include <fstream>
#include <limits>
#include <optional>
#include <string_view>
#endif

namespace NanaBox::GuestMemoryTelemetry
{
    struct Sample
    {
        std::uint64_t TotalBytes{};
        std::uint64_t AvailableBytes{};
        std::string BootId;
        std::uint64_t HotAddGranularityBytes{};
    };

#ifdef _WIN32
    inline std::string ReadBootId()
    {
        // The kernel exposes a per-boot GUID through SystemBootEnvironmentInformation.
        constexpr ULONG SystemBootEnvironmentInformation = 90;
        struct BootEnvironment
        {
            GUID BootIdentifier;
            DWORD FirmwareType;
            ULONGLONG BootFlags;
        };
        using QuerySystemInformation = LONG (NTAPI*)(ULONG, void*, ULONG, ULONG*);
        auto module = ::GetModuleHandleW(L"ntdll.dll");
        auto query = module ? reinterpret_cast<QuerySystemInformation>(
            ::GetProcAddress(module, "NtQuerySystemInformation")) : nullptr;
        BootEnvironment environment{};
        if (!query || query(SystemBootEnvironmentInformation, &environment,
            static_cast<ULONG>(sizeof(environment)), nullptr) < 0 ||
            ::IsEqualGUID(environment.BootIdentifier, GUID{}))
            throw std::runtime_error("Current guest boot identity is unavailable");

        auto const& id = environment.BootIdentifier;
        char value[37]{};
        if (std::snprintf(value, sizeof(value), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            static_cast<unsigned long>(id.Data1), static_cast<unsigned>(id.Data2),
            static_cast<unsigned>(id.Data3), static_cast<unsigned>(id.Data4[0]),
            static_cast<unsigned>(id.Data4[1]), static_cast<unsigned>(id.Data4[2]),
            static_cast<unsigned>(id.Data4[3]), static_cast<unsigned>(id.Data4[4]),
            static_cast<unsigned>(id.Data4[5]), static_cast<unsigned>(id.Data4[6]),
            static_cast<unsigned>(id.Data4[7])) != 36)
            throw std::runtime_error("Current guest boot identity is invalid");
        return value;
    }

    inline Sample Query()
    {
        auto bootId = ReadBootId();
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (!::GlobalMemoryStatusEx(&memory) || !memory.ullTotalPhys || memory.ullAvailPhys > memory.ullTotalPhys)
            throw std::runtime_error("Current guest physical memory statistics are unavailable");
        return {memory.ullTotalPhys, memory.ullAvailPhys, bootId};
    }
#else
    inline std::string ReadBootId()
    {
        std::ifstream input("/proc/sys/kernel/random/boot_id");
        std::string value;
        if (!std::getline(input, value) || value.size() != 36)
            throw std::runtime_error("Current guest boot identity is unavailable");
        bool nonzero = false;
        for (std::size_t index = 0; index < value.size(); ++index)
        {
            auto ch = value[index];
            if (index == 8 || index == 13 || index == 18 || index == 23)
            {
                if (ch == '-') continue;
            }
            else if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))
            {
                nonzero = nonzero || ch != '0';
                continue;
            }
            throw std::runtime_error("Current guest boot identity is invalid");
        }
        if (!nonzero) throw std::runtime_error("Current guest boot identity is invalid");
        return value;
    }

    inline std::uint64_t ReadMeminfoBytes(std::string_view value)
    {
        auto start = value.find_first_not_of(" \t");
        if (start == value.npos) throw std::runtime_error("Invalid guest physical memory statistic");
        std::uint64_t kibibytes = 0;
        auto end = value.data() + value.size();
        auto parsed = std::from_chars(value.data() + start, end, kibibytes);
        auto units = value.find_first_not_of(" \t", static_cast<std::size_t>(parsed.ptr - value.data()));
        if (parsed.ec != std::errc{} || parsed.ptr == end || (*parsed.ptr != ' ' && *parsed.ptr != '\t') ||
            units == value.npos || value.substr(units) != "kB" ||
            kibibytes > std::numeric_limits<std::uint64_t>::max() / 1024)
            throw std::runtime_error("Invalid guest physical memory statistic");
        return kibibytes * 1024;
    }

    inline std::uint64_t ReadHotAddGranularity()
    {
        std::ifstream input("/sys/devices/system/memory/block_size_bytes");
        std::string value;
        if (!std::getline(input, value) || value.empty()) return 0;
        std::uint64_t bytes = 0;
        auto end = value.data() + value.size();
        auto parsed = std::from_chars(value.data(), end, bytes, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end || bytes < (2ull << 20) ||
            bytes > (16ull << 40) || (bytes & (bytes - 1)) != 0)
            return 0;
        return bytes;
    }

    inline Sample Query()
    {
        auto bootId = ReadBootId();
        std::ifstream input("/proc/meminfo");
        std::optional<std::uint64_t> total, available;
        std::string line;
        while (std::getline(input, line))
        {
            std::string_view field(line);
            constexpr std::string_view totalKey = "MemTotal:";
            constexpr std::string_view availableKey = "MemAvailable:";
            if (field.compare(0, totalKey.size(), totalKey) == 0)
            {
                if (total) throw std::runtime_error("Duplicate guest physical memory statistic");
                total = ReadMeminfoBytes(field.substr(totalKey.size()));
            }
            else if (field.compare(0, availableKey.size(), availableKey) == 0)
            {
                if (available) throw std::runtime_error("Duplicate guest physical memory statistic");
                available = ReadMeminfoBytes(field.substr(availableKey.size()));
            }
        }
        if (input.bad() || !total || !available || !*total || *available > *total)
            throw std::runtime_error("Current guest physical memory statistics are unavailable");
        return {*total, *available, bootId, ReadHotAddGranularity()};
    }
#endif
}
