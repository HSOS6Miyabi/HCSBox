// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <winrt/base.h>

namespace NanaBox
{
    struct GuestMemoryTelemetrySample
    {
        std::uint64_t TotalBytes{};
        std::uint64_t AvailableBytes{};
        std::string BootId;
        std::uint64_t HotAddGranularityBytes{};
    };

    std::optional<GuestMemoryTelemetrySample> QueryGuestMemoryTelemetry(winrt::guid const& RuntimeId,
        std::atomic<bool> const& Stop) noexcept;
}
