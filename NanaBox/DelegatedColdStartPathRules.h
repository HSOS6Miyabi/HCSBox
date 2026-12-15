// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::DelegatedColdStart
{
    // Deliberately reject UNC/device/volume aliases, ADS, relative paths,
    // controls, alternate separators and Win32 trailing-dot/space aliases.
    inline bool IsOrdinaryDrivePath(std::wstring_view value) noexcept
    {
        if (value.size() < 3 || value.size() >= 32767 || value[1] != L':' || value[2] != L'\\' ||
            !((value[0] >= L'A' && value[0] <= L'Z') || (value[0] >= L'a' && value[0] <= L'z'))) return false;
        std::size_t begin = 3;
        while (begin < value.size())
        {
            auto end = value.find(L'\\', begin);
            if (end == value.npos) end = value.size();
            auto name = value.substr(begin, end - begin);
            if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.front() == L' ') return false;
            for (auto c : name)
                if (c < 32 || c == L':' || c == L'/' || c == L'?' || c == L'*' || c == L'<' ||
                    c == L'>' || c == L'"' || c == L'|') return false;
            // Reject duplicate and trailing separators, except the drive root.
            if (end < value.size() && end + 1 == value.size()) return false;
            begin = end + 1;
        }
        return true;
    }
}
