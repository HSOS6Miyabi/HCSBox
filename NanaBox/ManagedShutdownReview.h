#pragma once

#include <cstdint>

namespace NanaBox::ManagedShutdownReview
{
    inline constexpr std::uint64_t MaxAgeMs = 60'000;

    constexpr bool Fresh(std::uint64_t inspectedAt, std::uint64_t confirmedAt) noexcept
    {
        return confirmedAt >= inspectedAt && confirmedAt - inspectedAt < MaxAgeMs;
    }
}
