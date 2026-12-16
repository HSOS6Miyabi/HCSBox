// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <optional>

namespace NanaBox
{
    struct EnhancedDisplayRequest
    {
        std::uint64_t Epoch;
        long Width, Height;
        std::uint32_t Scale;

        bool operator==(EnhancedDisplayRequest const& other) const noexcept
        {
            return Epoch == other.Epoch && Width == other.Width && Height == other.Height &&
                Scale == other.Scale;
        }
    };

    class EnhancedDisplaySubmission
    {
        std::optional<EnhancedDisplayRequest> InFlight, LastSubmitted;

    public:
        bool Begin(EnhancedDisplayRequest const& request)
        {
            if ((InFlight && InFlight->Epoch == request.Epoch) ||
                (LastSubmitted && *LastSubmitted == request)) return false;
            // Another submitted tuple may have superseded the old one, even
            // if reentry makes its eventual completion unusable.
            LastSubmitted.reset();
            InFlight = request;
            return true;
        }

        void Complete(EnhancedDisplayRequest const& submitted, EnhancedDisplayRequest const& current,
            bool accepted) noexcept
        {
            if (!InFlight || !(*InFlight == submitted)) return;
            InFlight.reset();
            if (accepted && submitted == current) LastSubmitted = submitted;
        }
    };
}
