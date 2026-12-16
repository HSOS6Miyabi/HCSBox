// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <chrono>
#include <cstdint>
#include <optional>

namespace NanaBox
{
    // Presentation witness only: not a resize, demand, or save admission.
    class DynamicMemoryObservation
    {
    public:
        using Clock = std::chrono::steady_clock;
        struct Evidence
        {
            char const* Condition;
            std::optional<std::uint64_t> AgeSeconds;
        };
        void Record(Clock::time_point time) noexcept { Observed = time; }
        void Clear() noexcept { Observed.reset(); }

        Evidence Describe(Clock::time_point now, bool enabled, bool suspended,
            bool pending, bool halted) const noexcept
        {
            auto condition = !enabled ? "Disabled" :
                pending && halted ? "ResizeUnconfirmed" :
                pending ? "ResizePending" :
                suspended ? "Suspended" :
                halted ? "AdjustmentHalted" :
                Observed && now >= *Observed ? "LastObserved" : "Unavailable";
            if (!Observed || now < *Observed) return {condition, std::nullopt};
            auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now - *Observed).count();
            return {condition, static_cast<std::uint64_t>(seconds)};
        }

    private:
        std::optional<Clock::time_point> Observed;
    };
}
