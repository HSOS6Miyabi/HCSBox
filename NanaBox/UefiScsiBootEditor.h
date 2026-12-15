// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "UefiScsiBoot.h"

namespace NanaBox::UefiScsiBootEditor
{
    inline bool ConfiguredBacking(std::string_view path) noexcept
    {
        return path.find('\0') == path.npos && path.find_first_not_of(" \t\r\n") != path.npos;
    }

    inline std::vector<std::string> Choices(std::vector<std::string_view> const& controllers,
        std::vector<UefiScsiBoot::Slot> const& slots)
    {
        std::vector<std::string> result;
        for (auto item : controllers)
        {
            try { result.push_back(UefiScsiBoot::Resolve(item, 0, controllers, slots)); }
            catch (std::invalid_argument const&) {}
        }
        return result;
    }

    inline int RetainedChoice(std::vector<std::string> const& candidates, std::string_view requested)
    {
        auto key = UefiScsiBoot::CanonicalControllerGuid(requested);
        if (key.empty()) return -1;
        for (std::size_t i = 0; i < candidates.size(); ++i)
            if (UefiScsiBoot::CanonicalControllerGuid(candidates[i]) == key)
                return static_cast<int>(i);
        return -1; // Never auto-select a different slot.
    }

    inline int StopChoice(std::optional<bool> stop) noexcept { return stop ? (*stop ? 1 : 2) : 0; }
    inline std::optional<bool> ReadStopChoice(int choice)
    {
        if (choice == 0) return {};
        if (choice == 1) return true;
        if (choice == 2) return false;
        throw std::invalid_argument("Invalid UEFI boot failure selection.");
    }
}
