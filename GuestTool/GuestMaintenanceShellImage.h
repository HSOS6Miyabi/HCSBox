// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace NanaBox::GuestToolMaintenanceShell
{
    // Bounded format/architecture probe, not signature, version, or loader
    // validation. No image is mapped or executed. See Microsoft PE Format.
    template<typename Read>
    bool IsX64Executable(std::uint64_t size, Read read)
    {
        auto word=[](unsigned char const* pointer)
        {return std::uint32_t(pointer[0]) | (std::uint32_t(pointer[1]) << 8);};
        std::array<unsigned char,64> dos{};
        if (size<dos.size() || !read(0,dos.data(),dos.size()) || word(dos.data())!=0x5a4d)
            return false;
        auto const offset=word(dos.data()+60) | (word(dos.data()+62)<<16);
        // The normal apphost uses a small DOS stub; never seek an unbounded offset.
        constexpr std::uint32_t maxOffset=1024*1024;
        std::array<unsigned char,26> header{};
        if (offset<dos.size() || offset>maxOffset || offset>=size || size-offset<header.size() ||
            !read(offset,header.data(),header.size())) return false;
        if (word(header.data())!=0x4550 || word(header.data()+2)!=0 ||
            word(header.data()+4)!=0x8664 || word(header.data()+24)!=0x20b) return false;
        auto const sections=word(header.data()+6), optionalSize=word(header.data()+20);
        auto const characteristics=word(header.data()+22);
        return sections>0 && sections<=96 && optionalSize>=112 &&
            (characteristics&0x0002)!=0 && (characteristics&0x2000)==0 &&
            size-offset>=24u+optionalSize+40u*sections;
    }
}
