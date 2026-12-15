// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Behavioral checks for the production dynamic-memory target selector.
#include "../NanaBox/DynamicMemoryPolicy.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{
    constexpr std::uint64_t TestMiB = 1024ull * 1024;

    struct Policy
    {
        std::uint64_t MinimumMiB = 512;
        std::uint64_t MaximumMiB = 16384;
        std::uint32_t BufferPercent = 20;
    };

    int Cases = 0;
    int Failures = 0;

    void Check(bool Condition, char const* Label)
    {
        ++Cases;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Label << '\n';
    }

    void TestAssignmentUnitCalibration()
    {
        auto Pages512 = NanaBox::CalibrateDynamicMemoryUnits(131072, 512);
        Check(Pages512 && *Pages512 == 256,
            "calibrates 512 MiB from the observed 131072 4 KiB pages");

        auto Pages768 = NanaBox::CalibrateDynamicMemoryUnits(196608, 768);
        Check(Pages768 && *Pages768 == 256,
            "calibrates 768 MiB from the observed 196608 4 KiB pages");

        auto MiBUnits = NanaBox::CalibrateDynamicMemoryUnits(512, 512);
        Check(MiBUnits && *MiBUnits == 1, "accepts exact MiB assignment units");

        auto ByteUnits = NanaBox::CalibrateDynamicMemoryUnits(512 * TestMiB, 512);
        Check(ByteUnits && *ByteUnits == TestMiB, "accepts exact byte assignment units");

        auto Pages633Raw = std::uint64_t{633} * 256;
        auto Pages633 = NanaBox::CalibrateDynamicMemoryUnits(Pages633Raw, 633);
        Check(Pages633 && *Pages633 == 256 && Pages633Raw / *Pages633 == 633,
            "preserves a 633 MiB assignment exactly when calibrated in 4 KiB pages");

        Check(!NanaBox::CalibrateDynamicMemoryUnits(31, 31),
            "rejects a startup allocation below the supported range");
        Check(!NanaBox::CalibrateDynamicMemoryUnits(16777217, 16777217),
            "rejects a startup allocation above the supported range");
        Check(!NanaBox::CalibrateDynamicMemoryUnits(512 * 4096, 512),
            "rejects unknown assignment units");
        Check(!NanaBox::CalibrateDynamicMemoryUnits(196608, 512),
            "rejects an assignment that does not match the startup baseline");
        Check(!NanaBox::CalibrateDynamicMemoryUnits(0, 512),
            "rejects a zero assignment");
    }

    void TestPageAssignmentCorroboration()
    {
        using Node = NanaBox::DynamicMemoryNodePages;
        auto Raw32MiB = std::uint64_t{32} * NanaBox::DynamicMemoryPagesPerMiB;
        Check(NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 1, {{0, Raw32MiB}}),
            "corroborates a single complete ordinal node whose pages sum to the raw assignment");

        std::vector<Node> MaximumNodes;
        for (std::uint64_t Index = 0; Index < 256; ++Index)
            MaximumNodes.push_back({Index, 32});
        Check(NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 256, MaximumNodes),
            "accepts the maximum 256-node topology with complete ordinal indexes and an exact sum");

        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 0, {}),
            "rejects an empty node topology");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 257, {}),
            "rejects a node count above 256");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 2, {{0, Raw32MiB}}),
            "requires the returned node count to match the declared count");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 3,
            {{0, 3000}, {0, 3000}, {2, 2192}}),
            "rejects duplicate ordinal node indexes");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 3,
            {{0, 3000}, {1, 3000}, {3, 2192}}),
            "rejects an ordinal index outside the declared node count");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 3,
            {{0, 3000}, {1, 3000}, {1, 2192}}),
            "rejects a topology with a missing ordinal index");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 2,
            {{0, 4096}, {1, 4095}}),
            "rejects node-page totals below the raw assignment");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 2,
            {{0, 4096}, {1, 4097}}),
            "rejects node-page totals above the raw assignment");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB, 1,
            {{0, (std::numeric_limits<std::uint64_t>::max)()}}),
            "rejects page counts that exceed the remaining unsigned assignment range");
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(Raw32MiB + 1, 1,
            {{0, Raw32MiB + 1}}),
            "requires the raw assignment to be divisible by 256 pages per MiB");

        auto BelowMinimum = std::uint64_t{31} * NanaBox::DynamicMemoryPagesPerMiB;
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(BelowMinimum, 1, {{0, BelowMinimum}}),
            "rejects normalized assignments below 32 MiB");
        auto Maximum = std::uint64_t{16777216} * NanaBox::DynamicMemoryPagesPerMiB;
        Check(NanaBox::CorroborateDynamicMemoryPageAssignment(Maximum, 1, {{0, Maximum}}),
            "accepts the inclusive 16777216 MiB normalized assignment limit");
        auto AboveMaximum = std::uint64_t{16777217} * NanaBox::DynamicMemoryPagesPerMiB;
        Check(!NanaBox::CorroborateDynamicMemoryPageAssignment(AboveMaximum, 1, {{0, AboveMaximum}}),
            "rejects normalized assignments above 16777216 MiB");
    }

    void TestUsableGuestTotalAfterConfirmedReclaim()
    {
        auto RawTotal = std::uint64_t{7995832} * 1024;
        auto Available = std::uint64_t{4462412} * 1024;
        auto ExpectedEffective = RawTotal - std::uint64_t{512} * TestMiB;
        auto Effective = NanaBox::DynamicMemoryUsableGuestBytes(
            7680, RawTotal, Available, 8192, RawTotal);
        Check(Effective && *Effective == ExpectedEffective && *Effective < 7680 * TestMiB,
            "confirmed 512 MiB reclaim normalizes the fixed 7995832 KiB guest MemTotal");
        Check(Effective && Available <= *Effective,
            "retained available memory remains valid against the effective guest total");

        Policy Settings{512, 8192, 20};
        NanaBox::DynamicMemoryDemandHistory History{"boot-a", 0};
        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 7680, *Effective, Available,
            "boot-a", History, 8192, 128);
        Check(Target == 7680 && History.LowDemandSamples == 1,
            "normalized guest demand enters the ordinary shrink hysteresis instead of being rejected");
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 7680, *Effective, Available,
            "boot-a", History, 8192, 128);
        Check(Target == 7680 && History.LowDemandSamples == 2,
            "normalized demand remains stable through the second low-demand sample");
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 7680, *Effective, Available,
            "boot-a", History, 8192, 128);
        Check(Target == 7168 && History.LowDemandSamples == 0,
            "normalized demand produces the ordinary bounded, 2 MiB-aligned shrink target");

        Check(!NanaBox::DynamicMemoryUsableGuestBytes(7680, RawTotal, Available),
            "does not reinterpret an over-assignment MemTotal without confirmed reclaim coverage");
        Check(!NanaBox::DynamicMemoryUsableGuestBytes(7680,
            std::uint64_t{8193} * TestMiB, Available, 8192, RawTotal),
            "rejects a guest total above the verified backed coverage");
        Check(!NanaBox::DynamicMemoryUsableGuestBytes(7680, RawTotal, Available,
            (std::numeric_limits<std::uint64_t>::max)(), RawTotal),
            "rejects reclaim-coverage arithmetic that would overflow bytes");
        Check(!NanaBox::DynamicMemoryUsableGuestBytes(7680, RawTotal,
            ExpectedEffective + 1, 8192, RawTotal),
            "rejects a transient available counter above the effective guest total");

        auto CurrentGuestTotal = std::uint64_t{7500} * TestMiB;
        auto Current = NanaBox::DynamicMemoryUsableGuestBytes(7680, CurrentGuestTotal,
            std::uint64_t{4000} * TestMiB, 8192, RawTotal);
        Check(Current && *Current == CurrentGuestTotal,
            "uses a naturally reduced guest MemTotal directly without subtracting reclaimed pages twice");

        auto Restored = NanaBox::DynamicMemoryUsableGuestBytes(8192, RawTotal, Available, 8192, RawTotal);
        Check(Restored && *Restored == RawTotal,
            "uses the raw guest total once assignment has reinflated to the verified backing range");

        Policy RaisedMinimum{7900, 8192, 20};
        History = {"boot-a", 0};
        Target = NanaBox::SelectDynamicMemoryTarget(RaisedMinimum, 7680, *Effective, Available,
            "boot-a", History, 8192, 128);
        Check(Target == 7900 && Target <= 8192,
            "a raised minimum remains inside verified coverage after guest-total normalization");
    }

    void TestUpwardSizingAndBounds()
    {
        Policy Settings;
        NanaBox::DynamicMemoryDemandHistory History;

        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 100 * TestMiB, "boot-a", History);
        Check(Target == 1152 && History.LowDemandSamples == 0,
            "high guest demand grows by one complete 128 MiB hot-add block");

        Settings.MaximumMiB = 1024;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 100 * TestMiB, "boot-a", History);
        Check(Target == 1024, "target never exceeds the configured maximum");

        Settings.MaximumMiB = 16384;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8192, 8192 * TestMiB, 0, "boot-a", History);
        Check(Target == 8704, "upward resize is limited to the 512 MiB per-sample step cap");

        Settings.MinimumMiB = 512;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 256, 200 * TestMiB, 100 * TestMiB, "boot-a", History);
        Check(Target == 384, "assignment below minimum advances by one bounded resize step");
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 384, 200 * TestMiB, 100 * TestMiB, "boot-a", History);
        Check(Target == 512, "a confirmed minimum adjustment can reach the configured minimum on the next step");
    }

    void TestTwoMiBQuantizationAndOddAssignments()
    {
        Policy Settings{512, 635, 5};
        NanaBox::DynamicMemoryDemandHistory History;
        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 632,
            632 * TestMiB, 30 * TestMiB, "boot-a", History, 640, 128);
        Check(Target == 634,
            "a 633 MiB demand rounds up to the native 634 MiB two-MiB boundary");

        Settings.MaximumMiB = 633;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 632,
            632 * TestMiB, 30 * TestMiB, "boot-a", History);
        Check(Target == 632 && Target <= Settings.MaximumMiB,
            "an odd maximum caps the aligned target at the largest supported even value");

        Settings = {512, 16384, 200};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 633,
            633 * TestMiB, 0, "boot-a", History, 640, 2);
        Check(Target == 760 && Target % 2 == 0 && Target - 633 <= 128,
            "odd startup assignment grows by one capped step and lands on an even target");

        Settings = {512, 8192, 20};
        History = {"boot-a", 0};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8193,
            8193 * TestMiB, 8192 * TestMiB, "boot-a", History);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8193,
            8193 * TestMiB, 8192 * TestMiB, "boot-a", History);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8193,
            8193 * TestMiB, 8192 * TestMiB, "boot-a", History);
        Check(Target == 7682 && Target % 2 == 0 && 8193 - Target <= 512,
            "odd assignment shrinks within the 512 MiB cap and lands on an even target");
    }

    void TestHotAddCoverageAndQuanta()
    {
        Policy Settings{512, 2048, 20};
        NanaBox::DynamicMemoryDemandHistory History;
        bool GrowthLimited = true;
        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 512,
            512 * TestMiB, 82 * TestMiB, "boot-a", History, 512, 128, &GrowthLimited);
        Check(Target == 640 && !GrowthLimited,
            "512 MiB assignment grows by one complete 128 MiB hot-add block for 516 MiB demand");

        Settings.MaximumMiB = 600;
        GrowthLimited = false;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 512,
            512 * TestMiB, 82 * TestMiB, "boot-a", History, 512, 128, &GrowthLimited);
        Check(Target == 512 && GrowthLimited,
            "growth waits when configured maximum cannot fit a full 128 MiB block");

        Settings.MaximumMiB = 2048;
        GrowthLimited = false;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 512,
            512 * TestMiB, 82 * TestMiB, "boot-a", History, 512, 0, &GrowthLimited);
        Check(Target == 512 && GrowthLimited,
            "unknown hot-add quantum prevents growth beyond verified coverage");

        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 512,
            512 * TestMiB, 82 * TestMiB, "boot-a", History, 640, 0, &GrowthLimited);
        Check(Target == 516 && !GrowthLimited,
            "unknown quantum still permits 2 MiB-aligned reinflation within verified 640 MiB coverage");

        Settings = {512, 2048, 5};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 520,
            520 * TestMiB, 24 * TestMiB, "boot-a", History, 520, 128, &GrowthLimited);
        Check(Target == 648 && !GrowthLimited,
            "520 MiB covered assignment grows by a full 128 MiB block to 648 rather than a partial target");

        Settings = {512, 2048, 20};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 512,
            512 * TestMiB, 82 * TestMiB, "boot-a", History, 512, 1024, &GrowthLimited);
        Check(Target == 1536 && !GrowthLimited,
            "a 1024 MiB quantum permits one complete block when the maximum fits it");

        Settings = {512, 2048, 20};
        History = {"boot-a", 0};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 640,
            640 * TestMiB, 600 * TestMiB, "boot-a", History, 640, 1024, &GrowthLimited);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 640,
            640 * TestMiB, 600 * TestMiB, "boot-a", History, 640, 1024, &GrowthLimited);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 640,
            640 * TestMiB, 600 * TestMiB, "boot-a", History, 640, 1024, &GrowthLimited);
        Check(Target == 512 && !GrowthLimited,
            "low-demand shrink remains 2 MiB aligned and independent of hot-add block size");
    }

    void TestDownwardHysteresisAndEpochReset()
    {
        Policy Settings;
        NanaBox::DynamicMemoryDemandHistory History{"boot-a", 0};

        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 900 * TestMiB, "boot-a", History);
        Check(Target == 1024 && History.LowDemandSamples == 1,
            "one low-demand sample does not reduce assignment");
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 900 * TestMiB, "boot-a", History);
        Check(Target == 1024 && History.LowDemandSamples == 2,
            "two low-demand samples still do not reduce assignment");
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 900 * TestMiB, "boot-a", History);
        Check(Target == 896 && History.LowDemandSamples == 0,
            "third consecutive low-demand sample reduces assignment by one 128 MiB step");

        History.LowDemandSamples = 2;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 900 * TestMiB, "boot-b", History);
        Check(Target == 1024 && History.BootId == "boot-b" && History.LowDemandSamples == 1,
            "new guest boot resets old-epoch low-demand history before counting the sample");

        Settings.MinimumMiB = 512;
        Settings.MaximumMiB = 8192;
        History = {"boot-b", 0};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8192, 8192 * TestMiB, 8191 * TestMiB, "boot-b", History);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8192, 8192 * TestMiB, 8191 * TestMiB, "boot-b", History);
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 8192, 8192 * TestMiB, 8191 * TestMiB, "boot-b", History);
        Check(Target == 7680, "downward resize is limited to the 512 MiB per-sample step cap");
    }

    void TestGuestDemandRequiresMatchingAssignmentReadbacks()
    {
        using NanaBox::DynamicMemoryDemandAssignmentIsCurrent;
        Check(DynamicMemoryDemandAssignmentIsCurrent(640, 640),
            "same settled assignment brackets the guest sample");
        Check(!DynamicMemoryDemandAssignmentIsCurrent(640, 768),
            "a sample taken during external growth is not safe to use");
        Check(!DynamicMemoryDemandAssignmentIsCurrent(640, 512),
            "a sample taken during external shrink is not safe to use");
        Check(!DynamicMemoryDemandAssignmentIsCurrent(640, std::nullopt),
            "pending or unavailable assignment does not authorize a resize");
        Check(!DynamicMemoryDemandAssignmentIsCurrent(0, 0),
            "matching but invalid zero readbacks do not authorize a resize");
    }

    void TestInvalidOrStaleSamplesDoNotChangeAssignment()
    {
        Policy Settings;
        NanaBox::DynamicMemoryDemandHistory History{"boot-a", 2};
        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 0, 0, "boot-a", History);
        Check(Target == 1024 && History.LowDemandSamples == 0, "zero-total sample is ignored and clears shrink history");

        History.LowDemandSamples = 2;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 1001 * TestMiB, "boot-a", History);
        Check(Target == 1024 && History.LowDemandSamples == 0, "impossible available-memory sample is ignored");

        History.LowDemandSamples = 2;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, (1024 * TestMiB) + 1, 100 * TestMiB, "boot-a", History);
        Check(Target == 1024 && History.LowDemandSamples == 0,
            "guest total at or above assigned capacity is treated as stale or inconsistent");

        History.LowDemandSamples = 2;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 900 * TestMiB, "", History);
        Check(Target == 1024 && History.LowDemandSamples == 0,
            "sample without a boot identity cannot trigger a resize");
    }
}

int main()
{
    TestAssignmentUnitCalibration();
    TestPageAssignmentCorroboration();
    TestUsableGuestTotalAfterConfirmedReclaim();
    TestUpwardSizingAndBounds();
    TestTwoMiBQuantizationAndOddAssignments();
    TestHotAddCoverageAndQuanta();
    TestDownwardHysteresisAndEpochReset();
    TestGuestDemandRequiresMatchingAssignmentReadbacks();
    TestInvalidOrStaleSamplesDoNotChangeAssignment();
    std::cout << Cases << " dynamic-memory policy checks; " << Failures << " failed\n";
    return Failures ? 1 : 0;
}
