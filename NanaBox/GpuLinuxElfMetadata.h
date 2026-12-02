// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <algorithm>
#include <utility>
#include <functional>
#include <string>
#include <vector>
#include <stdexcept>

namespace NanaBox::GpuDeployment
{
struct LinuxElfMetadata
{
    bool Elf = false;
    std::string Soname;
    std::vector<std::string> Needed, SearchPaths;
};
// ELF64 little-endian parser shared by production inspection and byte fixtures.
// Reads only bounded headers and the dynamic string table, never executes code.
inline LinuxElfMetadata InspectLinuxElf(std::uint64_t size, unsigned machine,
    std::function<std::vector<unsigned char>(std::uint64_t, std::size_t)> const &read)
{
    LinuxElfMetadata result;
    auto fail = []() { throw std::runtime_error("Invalid or unsupported Linux GPU ELF metadata"); };
    auto bytes = [&](std::uint64_t offset, std::size_t count) {
        if (offset > size || count > size - offset) fail();
        auto value = read(offset, count);
        if (value.size() != count) fail();
        return value;
    };
    auto header = bytes(0, static_cast<std::size_t>((std::min)(size, std::uint64_t(64))));
    if (header.size() < 4 || header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F')
        return result;
    result.Elf = true;
    if (header.size() != 64 || header[4] != 2 || header[5] != 1 || header[6] != 1) fail();
    auto number = [&](std::vector<unsigned char> const &data, std::size_t offset, unsigned width) {
        if (offset > data.size() || width > data.size() - offset) fail();
        std::uint64_t value = 0;
        for (unsigned index = 0; index < width; ++index) value |= std::uint64_t(data[offset + index]) << (8 * index);
        return value;
    };
    if (number(header, 20, 4) != 1 || number(header, 52, 2) != 64) fail();
    auto type = number(header, 16, 2);
    // Relocatable object/debug payloads are not loadable GPU userspace evidence.
    if (type == 1) { result.Elf = false; return result; }
    if (type != 2 && type != 3) fail();
    if (number(header, 18, 2) != machine) fail();
    auto phoff = number(header, 32, 8), stride = number(header, 54, 2), count = number(header, 56, 2);
    if (!count) { result.Elf = false; return result; }
    if (stride != 56 || count > 2048 || phoff > size || count > (size - phoff) / stride) fail();
    struct Segment { std::uint64_t Offset, Address, Size; };
    std::vector<Segment> loads;
    std::uint64_t dynamicOffset = 0, dynamicSize = 0;
    for (std::uint64_t index = 0; index < count; ++index)
    {
        auto entry = bytes(phoff + index * stride, 56);
        auto segmentType = number(entry, 0, 4), offset = number(entry, 8, 8), length = number(entry, 32, 8);
        if (offset > size || length > size - offset) fail();
        if (segmentType == 1 && length) loads.push_back({offset, number(entry, 16, 8), length});
        if (segmentType == 2)
        {
            if (dynamicSize || length > 1024 * 1024 || length % 16) fail();
            dynamicOffset = offset; dynamicSize = length;
        }
    }
    if (loads.empty()) { result.Elf = false; return result; }
    if (!dynamicSize) return result;
    auto dynamic = bytes(dynamicOffset, static_cast<std::size_t>(dynamicSize));
    std::uint64_t stringsAddress = 0, stringsSize = 0;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> names;
    bool terminated = false;
    for (std::size_t offset = 0; offset < dynamic.size(); offset += 16)
    {
        auto tag = number(dynamic, offset, 8), value = number(dynamic, offset + 8, 8);
        if (!tag) { terminated = true; break; }
        if (tag == 5) stringsAddress = value;
        else if (tag == 10) stringsSize = value;
        else if (tag == 1 || tag == 14 || tag == 15 || tag == 29) names.emplace_back(tag, value);
        if (names.size() > 4096) fail();
    }
    if (!terminated) fail();
    if (names.empty()) return result;
    if (!stringsSize || stringsSize > 8 * 1024 * 1024) fail();
    std::uint64_t stringsOffset = 0;
    bool mapped = false;
    for (auto const &load : loads)
        if (stringsAddress >= load.Address && stringsAddress - load.Address < load.Size &&
            stringsSize <= load.Size - (stringsAddress - load.Address))
        {
            if (mapped) fail();
            stringsOffset = load.Offset + (stringsAddress - load.Address); mapped = true;
        }
    if (!mapped) fail();
    auto strings = bytes(stringsOffset, static_cast<std::size_t>(stringsSize));
    for (auto const &[tag, offset] : names)
    {
        if (offset >= strings.size()) fail();
        std::string value;
        for (auto index = static_cast<std::size_t>(offset); index < strings.size() && strings[index]; ++index)
        {
            if (value.size() == 4096 || strings[index] < 32 || strings[index] > 126) fail();
            value += static_cast<char>(strings[index]);
        }
        if (offset + value.size() >= strings.size() || value.empty()) fail();
        if (tag == 1) result.Needed.push_back(value);
        else if (tag == 14) { if (!result.Soname.empty()) fail(); result.Soname = value; }
        else result.SearchPaths.push_back(value);
    }
    return result;
}
}
