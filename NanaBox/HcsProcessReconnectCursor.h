// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace NanaBox::HcsWorkflows
{
    constexpr bool ExactRuntimeReply(std::string_view expected,std::string_view observed) noexcept
    {return !expected.empty()&&expected==observed;}
    constexpr int PreserveSessionIndex(int exactSurvivor) noexcept
    {return exactSurvivor>=0?exactSurvivor:-1;}
    constexpr bool ReleasedSessionActionAvailable(bool released,std::string_view action) noexcept
    {return !released||action=="Read";}

    // Belongs to one opaque session in one foreground/connected runtime epoch.
    // A view never fabricates cursor zero or retries an uncertain input write.
    class ReconnectInputCursor
    {
        std::uint64_t HighWater = 0;
        std::optional<std::uint64_t> Current;
        bool Closed = false;

    public:
        void Observe(bool exactEpochAndSession, bool open, std::uint64_t accepted) noexcept
        {
            if (!exactEpochAndSession || Closed) return;
            if (!open) { Closed = true; Current.reset(); return; }
            if (accepted < HighWater) return;
            HighWater = accepted;
            Current = accepted;
        }
        void Invalidate() noexcept { Current.reset(); }
        std::optional<std::uint64_t> Expected() const noexcept { return Current; }
    };
}
