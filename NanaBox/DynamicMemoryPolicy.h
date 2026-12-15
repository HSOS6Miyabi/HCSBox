// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <bitset>
#include <cstdint>
#include <string>
#include <string_view>
#include <optional>
#include <vector>

namespace NanaBox
{
    inline constexpr std::uint64_t DynamicMemoryPagesPerMiB = 256;

    // HCS versions expose AssignedMemory without a documented unit. Establish
    // units only from the exact known initial allocation of this runtime.
    // Windows 10 native acceptance reports 4 KiB pages (256 units per MiB).
    inline std::optional<std::uint64_t> CalibrateDynamicMemoryUnits(
        std::uint64_t RawAssignment, std::uint64_t InitialMiB)
    {
        if (InitialMiB < 32 || InitialMiB > 16777216) return {};
        for (std::uint64_t units : {std::uint64_t{1}, DynamicMemoryPagesPerMiB, std::uint64_t{1048576}})
            if (RawAssignment == InitialMiB * units) return units;
        return {};
    }

    struct DynamicMemoryNodePages
    {
        std::uint64_t Index;
        std::uint64_t Pages;
    };

    // Corroborate the observed 4 KiB encoding when the starting allocation is
    // unavailable, as can happen after restoring a resized VM. A node's usage
    // alone cannot establish assignment, especially with deferred backing.
    inline bool CorroborateDynamicMemoryPageAssignment(std::uint64_t RawAssignment,
        std::uint64_t DeclaredNodeCount, std::vector<DynamicMemoryNodePages> const& Nodes) noexcept
    {
        constexpr std::size_t MaximumNodes = 256;
        if (!DeclaredNodeCount || DeclaredNodeCount > MaximumNodes || Nodes.size() != DeclaredNodeCount ||
            RawAssignment % DynamicMemoryPagesPerMiB)
            return false;
        auto AssignedMiB = RawAssignment / DynamicMemoryPagesPerMiB;
        if (AssignedMiB < 32 || AssignedMiB > 16777216) return false;

        std::bitset<MaximumNodes> Seen;
        std::uint64_t Sum = 0;
        for (auto const& Node : Nodes)
        {
            if (Node.Index >= DeclaredNodeCount || Seen[static_cast<std::size_t>(Node.Index)] ||
                Node.Pages > RawAssignment - Sum)
                return false;
            Seen.set(static_cast<std::size_t>(Node.Index));
            Sum += Node.Pages;
        }
        return Sum == RawAssignment;
    }

    // A guest RPC can take long enough for the HCS assignment to change.
    // Only use demand when the same settled assignment brackets that RPC.
    // This detects disagreement, not all intervening outside actions.
    inline bool DynamicMemoryDemandAssignmentIsCurrent(std::uint64_t Before,
        std::optional<std::uint64_t> After) noexcept
    {
        return Before != 0 && After && Before == *After;
    }

    struct DynamicMemoryDemandHistory
    {
        std::string BootId;
        unsigned LowDemandSamples = 0;
    };

    inline std::optional<std::uint64_t> DynamicMemoryUsableGuestBytes(std::uint64_t AssignedMiB,
        std::uint64_t GuestTotal, std::uint64_t GuestAvailable, std::uint64_t ReclaimCoverageMiB = 0,
        std::uint64_t UnreclaimedGuestTotal = 0) noexcept
    {
        constexpr std::uint64_t MiB = 1024ull * 1024;
        if (!GuestTotal || GuestAvailable > GuestTotal) return {};
        auto GuestTotalMiB = (GuestTotal - 1) / MiB + 1;
        bool FixedTotal = ReclaimCoverageMiB > AssignedMiB && GuestTotal == UnreclaimedGuestTotal;
        if (GuestTotalMiB <= AssignedMiB && !FixedTotal) return GuestTotal;

        // Older Linux guests may retain the unballooned MemTotal after HCS
        // reclaim. Preserve the firmware reservation within the backed range.
        if (ReclaimCoverageMiB <= AssignedMiB || ReclaimCoverageMiB < GuestTotalMiB ||
            ReclaimCoverageMiB > UINT64_MAX / MiB)
            return {};
        auto Reclaimed = (ReclaimCoverageMiB - AssignedMiB) * MiB;
        if (Reclaimed >= GuestTotal || GuestAvailable > GuestTotal - Reclaimed) return {};
        return GuestTotal - Reclaimed;
    }

    // Call with an HCS-confirmed assignment and one fresh guest RAM sample.
    // Guest-visible RAM can be lower due to firmware/MMIO reservations.
    template<class Policy>
    std::uint64_t SelectDynamicMemoryTarget(Policy const& Settings, std::uint64_t Assigned,
        std::uint64_t GuestTotal, std::uint64_t GuestAvailable, std::string_view BootId,
        DynamicMemoryDemandHistory& History, std::uint64_t CoverageMiB = 0,
        std::uint64_t HotAddQuantumMiB = 128, bool* GrowthLimited = nullptr)
    {
        constexpr std::uint64_t MiB = 1024ull * 1024;
        if (GrowthLimited) *GrowthLimited = false;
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
        auto Grow = [&](std::uint64_t Value)
        {
            if (MinimumAligned > MaximumAligned)
            {
                if (GrowthLimited) *GrowthLimited = true;
                return Assigned;
            }
            // A live minimum increase can require multiple growth steps.
            auto MinimumProgress = Assigned < MinimumAligned ? Assigned + 1 : MinimumAligned;
            auto Limit = (std::min)(MaximumAligned, (Assigned + Step) & ~std::uint64_t{1});
            auto Covered = (std::max)(CoverageMiB, Assigned);
            auto Reinflate = (std::min)(Covered & ~std::uint64_t{1}, Limit);
            auto Target = Align(Value);
            if (Target > Assigned && Target >= MinimumProgress && Target <= Reinflate) return Target;

            // New guest memory needs complete blocks. Count from the end of
            // already backed memory, even when startup is not block aligned.
            if (Target > Covered && !(Covered & 1) && HotAddQuantumMiB >= 2 &&
                !(HotAddQuantumMiB & (HotAddQuantumMiB - 1)))
            {
                auto HotAddStep = (std::max)(Step, HotAddQuantumMiB);
                auto HotAddLimit = Assigned + (std::min)(HotAddStep, MaximumAligned - Assigned);
                auto WholeBlocks = HotAddLimit > Covered ? (HotAddLimit - Covered) / HotAddQuantumMiB : 0;
                auto NeededBlocks = (Target - Covered - 1) / HotAddQuantumMiB + 1;
                auto Complete = Covered + (std::min)(WholeBlocks, NeededBlocks) * HotAddQuantumMiB;
                if (WholeBlocks && Complete >= MinimumProgress) return Complete;
            }
            if (GrowthLimited) *GrowthLimited = true;
            if (Reinflate > Assigned && Reinflate >= MinimumProgress) return Reinflate;
            return Assigned;
        };

        if (Assigned < Settings.MinimumMiB)
        {
            History.LowDemandSamples = 0;
            return Grow(Settings.MinimumMiB);
        }
        if (Desired > Assigned && (Desired - Assigned >= 64 || GuestAvailable < 128 * MiB))
        {
            History.LowDemandSamples = 0;
            return Grow(Assigned + (std::min)(Desired - Assigned, Step));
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
