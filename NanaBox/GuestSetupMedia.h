#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>

namespace NanaBox
{
    // A narrow reader for the exact stored installer member. The caller
    // must already have verified the SHA-256 of this release archive and
    // must keep its bytes alive while using the returned view.
    inline std::span<const unsigned char> GuestSetupMember(
        std::span<const unsigned char> package, bool singleRootEntry = false, bool requireFallbackScript = false)
    {
        constexpr std::size_t endSize = 22, centralSize = 46, localSize = 30;
        constexpr std::string_view wanted = "HCSBoxGuestToolSetup.exe";
        auto require = [](bool condition)
        {
            if (!condition) throw std::invalid_argument("Invalid Guest Tool ZIP archive");
        };
        require(package.size() >= endSize && package.size() <= 32u * 1024 * 1024);
        auto u16 = [&](std::size_t p)
        {
            return std::uint32_t(package[p]) | (std::uint32_t(package[p + 1]) << 8);
        };
        auto u32 = [&](std::size_t p) { return u16(p) | (u16(p + 2) << 16); };
        auto named = [&](std::size_t offset, std::size_t length)
        {
            return std::string_view(reinterpret_cast<const char*>(package.data() + offset),
                length) == wanted;
        };

        // The maximum standard ZIP comment length bounds the backward scan.
        auto e = package.size() - endSize;
        const auto earliest = e > 0xffffu ? e - 0xffffu : 0;
        for (;; --e)
        {
            if (u32(e) == 0x06054b50 && u16(e + 20) == package.size() - e - endSize)
                break;
            require(e > earliest);
        }
        const auto count = u16(e + 10);
        const std::size_t central = u32(e + 16);
        require(u16(e + 4) == 0 && u16(e + 6) == 0 && u16(e + 8) == count
            && count != 0xffff && central <= e && u32(e + 12) == e - central);
        if (singleRootEntry) require(count == 1);

        std::span<const unsigned char> result;
        bool fallbackScript = false;
        auto c = central;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            require(e - c >= centralSize && u32(c) == 0x02014b50 && u16(c + 34) == 0);
            const auto nameSize = u16(c + 28);
            const auto variableSize = nameSize + u16(c + 30) + u16(c + 32);
            require(variableSize <= e - c - centralSize);
            if (requireFallbackScript)
            {
                constexpr std::string_view script = "InstallWindowsGuest.ps1";
                std::string_view const name(reinterpret_cast<char const*>(package.data() + c + centralSize), nameSize);
                const auto leaf=name.substr(name.find_last_of("/\\")+1);
                auto lower=[](char ch){return ch>='A' && ch<='Z'?ch+('a'-'A'):ch;};
                bool same=leaf.size()==script.size();
                for(std::size_t n=0;same && n<script.size();++n)
                    same=lower(leaf[n])==lower(script[n]);
                if (same)
                {
                    const auto flags = u16(c + 8), method = u16(c + 10);
                    const auto crc = u32(c + 16);
                    const std::size_t compressed = u32(c + 20), size = u32(c + 24), l = u32(c + 42);
                    // The official companion packager uses a seekable ZIP.
                    // Check the script's record and byte range, not the
                    // decoded script or integrity of its compressed stream.
                    require(!fallbackScript && name==script && compressed && size &&
                        (method==0 || method==8) && (flags & ~(method==8 ? 0x806u : 0x800u))==0 &&
                        (method!=0 || compressed==size) && l<=central && central-l>=localSize);
                    require(u32(l)==0x04034b50 && u16(l+6)==flags && u16(l+8)==method &&
                        u32(l+14)==crc && u32(l+18)==compressed && u32(l+22)==size && u16(l+26)==nameSize);
                    const auto localVariable = nameSize + u16(l+28);
                    require(localVariable<=central-l-localSize &&
                        std::string_view(reinterpret_cast<char const*>(package.data()+l+localSize),nameSize)==script &&
                        compressed<=central-l-localSize-localVariable);
                    fallbackScript = true;
                }
            }
            if (named(c + centralSize, nameSize))
            {
                require(result.empty());
                const auto flags = u16(c + 8);
                const auto crc = u32(c + 16);
                const std::size_t size = u32(c + 20), l = u32(c + 42);
                // Support only a stored, nonempty member with known size
                // and CRC in both headers (UTF-8 flag is harmless).
                require((flags & ~0x800u) == 0 && u16(c + 10) == 0 && size > 0
                    && u32(c + 24) == size && l <= central && central - l >= localSize);
                require(u32(l) == 0x04034b50 && u16(l + 6) == flags && u16(l + 8) == 0
                    && u32(l + 14) == crc && u32(l + 18) == size && u32(l + 22) == size
                    && u16(l + 26) == nameSize);
                const auto localVariable = nameSize + u16(l + 28);
                require(localVariable <= central - l - localSize && named(l + localSize, nameSize));
                const auto payload = l + localSize + localVariable;
                require(size <= central - payload);
                if (singleRootEntry) require(l == 0 && size == central - payload);
                result = package.subspan(payload, size);

                constexpr auto table = []
                {
                    std::array<std::uint32_t, 256> values{};
                    for (std::uint32_t n = 0; n < values.size(); ++n)
                    {
                        auto value = n;
                        for (int bit = 0; bit < 8; ++bit)
                            value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
                        values[n] = value;
                    }
                    return values;
                }();
                std::uint32_t check = 0xffffffffu;
                for (auto value : result)
                    check = (check >> 8) ^ table[(check ^ value) & 0xffu];
                require((check ^ 0xffffffffu) == crc);
            }
            c += centralSize + variableSize;
        }
        require(c == e && (!requireFallbackScript || fallbackScript));
        return result;
    }

    inline void RequireGuestSetupPeMachine(std::span<const unsigned char> setup, std::uint32_t machine)
    {
        auto u16 = [&](std::size_t p)
        {
            return std::uint32_t(setup[p]) | (std::uint32_t(setup[p + 1]) << 8);
        };
        const auto valid = [&]()
        {
            if (setup.size() < 64 || u16(0) != 0x5a4d) return false;
            const std::size_t pe = u16(60) | (u16(62) << 16);
            if (pe < 64 || pe > setup.size() - 26) return false;
            const auto optionalSize = u16(pe + 20);
            const auto characteristics = u16(pe + 22);
            return u16(pe) == 0x4550 && u16(pe + 2) == 0 && u16(pe + 4) == machine &&
                optionalSize >= 112 && optionalSize <= setup.size() - pe - 24 &&
                (characteristics & 0x2002) == 0x0002 && u16(pe + 24) == 0x020b;
        };
        if (!valid()) throw std::invalid_argument("The setup launcher must be a native Windows executable for this package architecture.");
    }

    inline std::span<const unsigned char> GuestX64SetupMember(std::span<const unsigned char> package,
        bool setupCompanion = false)
    {
        const auto setup = GuestSetupMember(package, false, setupCompanion);
        // A genuine older archive can omit the launcher; malformed launchers
        // are not treated as absent and never silently select the fallback.
        if (!setup.empty()) RequireGuestSetupPeMachine(setup, 0x8664);
        return setup;
    }

    inline std::span<const unsigned char> GuestArm64SetupMember(std::span<const unsigned char> package)
    {
        const auto setup = GuestSetupMember(package, true);
        RequireGuestSetupPeMachine(setup, 0xaa64);
        return setup;
    }
}
