// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <string_view>

namespace NanaBox::RuntimeServicePreflight
{
    struct Actions
    {
        bool Install = false;
        bool Upgrade = false;
    };

    // An empty, complete inventory is not the same as failed discovery.
    // Never enable a disruptive service upgrade using its catalog label alone.
    constexpr Actions Allowed(bool Complete, bool HasService, std::string_view State, bool LiveImageMatches) noexcept
    {
        if (!HasService) return {Complete, false};
        if (State == "Stopped") return {true, false};
        if (State == "Running" && LiveImageMatches) return {false, true};
        return {};
    }
}
