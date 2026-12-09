// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <optional>

namespace NanaBox
{
    // HCS versions expose AssignedMemory without a documented unit. Establish
    // units only from the exact known initial allocation of this runtime.
    // Windows 10 native acceptance reports 4 KiB pages (256 units per MiB).
    inline std::optional<std::uint64_t> CalibrateDynamicMemoryUnits(
        std::uint64_t RawAssignment, std::uint64_t InitialMiB)
    {
        if (InitialMiB < 32 || InitialMiB > 16777216) return {};
        for (std::uint64_t units : {1ull, 256ull, 1048576ull})
            if (RawAssignment == InitialMiB * units) return units;
        return {};
    }

    struct DynamicMemoryDemandHistory
    {
        std::string BootId;
        unsigned LowDemandSamples = 0;
    };

    // Call with an HCS-confirmed assignment and one fresh guest RAM sample.
    // Guest-visible RAM can be lower due to firmware/MMIO reservations.
    template<class Policy>
    std::uint64_t SelectDynamicMemoryTarget(Policy const& Settings, std::uint64_t Assigned,
        std::uint64_t GuestTotal, std::uint64_t GuestAvailable, std::string_view BootId,
        DynamicMemoryDemandHistory& History)
    {
        constexpr std::uint64_t MiB = 1024ull * 1024;
        if (BootId != History.BootId)
        {
            History.BootId = BootId;
            History.LowDemandSamples = 0;
        }
        if (BootId.empty() || !GuestTotal || GuestAvailable > GuestTotal || (GuestTotal - 1) / MiB >= Assigned)
        {
            History.LowDemandSamples = 0;
            return Assigned;
        }
        auto Usage = GuestTotal - GuestAvailable;
        auto UsedMiB = Usage / MiB + (Usage % MiB != 0);
        auto TotalMiB = (GuestTotal - 1) / MiB + 1;
        auto ReservedMiB = Assigned - TotalMiB;
        auto Buffer = (UsedMiB * Settings.BufferPercent + 99) / 100;
        auto BufferedDemand = UsedMiB + ReservedMiB + Buffer;
        auto Desired = (std::clamp)(BufferedDemand, Settings.MinimumMiB, Settings.MaximumMiB);
        auto Step = (std::clamp<std::uint64_t>)(Assigned / 8, 128, 512);
        // Large-page-backed HCS memory updates need a 2 MiB boundary.
        // Native acceptance on Windows 10 ignored 633 MiB, but applied 634 MiB.
        auto MinimumAligned = (Settings.MinimumMiB + 1) & ~std::uint64_t{1};
        auto MaximumAligned = Settings.MaximumMiB & ~std::uint64_t{1};
        auto Align = [&](std::uint64_t Value)
        {
            if (MinimumAligned > MaximumAligned) return Assigned;
            Value = (std::clamp)((Value + 1) & ~std::uint64_t{1}, MinimumAligned, MaximumAligned);
            if (Value > Assigned) return (std::min)(Value, (Assigned + Step) & ~std::uint64_t{1});
            if (Value < Assigned)
            {
                auto Floor = Assigned > Step ? Assigned - Step : 0;
                return (std::max)(Value, (Floor + 1) & ~std::uint64_t{1});
            }
            return Assigned;
        };

        if (Assigned < Settings.MinimumMiB)
        {
            History.LowDemandSamples = 0;
            return Align(Settings.MinimumMiB);
        }
        if (Desired > Assigned && (Desired - Assigned >= 64 || GuestAvailable < 128 * MiB))
        {
            History.LowDemandSamples = 0;
            return Align(Assigned + (std::min)(Desired - Assigned, Step));
        }
        if (Desired < Assigned && (Assigned - Desired >= 128 || Assigned > Settings.MaximumMiB) &&
            GuestAvailable >= 256 * MiB && BufferedDemand <= Settings.MaximumMiB)
        {
            if (++History.LowDemandSamples < 3) return Assigned;
            History.LowDemandSamples = 0;
            return Align(Assigned - (std::min)(Assigned - Desired, Step));
        }
        History.LowDemandSamples = 0;
        return Assigned;
    }
}
