// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <optional>

namespace NanaBox::HcsWorkflows
{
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
