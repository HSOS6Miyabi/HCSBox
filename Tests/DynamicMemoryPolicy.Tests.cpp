// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Behavioral checks for the production dynamic-memory target selector.
#include "../NanaBox/DynamicMemoryPolicy.h"

#include <cstdint>
#include <iostream>
#include <string>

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

    void TestUpwardSizingAndBounds()
    {
        Policy Settings;
        NanaBox::DynamicMemoryDemandHistory History;

        auto Target = NanaBox::SelectDynamicMemoryTarget(Settings, 1024, 1000 * TestMiB, 100 * TestMiB, "boot-a", History);
        Check(Target == 1104 && History.LowDemandSamples == 0,
            "high guest demand increases assignment by the computed buffer and reservation");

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
            632 * TestMiB, 30 * TestMiB, "boot-a", History);
        Check(Target == 634,
            "a 633 MiB demand rounds up to the native 634 MiB two-MiB boundary");

        Settings.MaximumMiB = 633;
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 632,
            632 * TestMiB, 30 * TestMiB, "boot-a", History);
        Check(Target == 632 && Target <= Settings.MaximumMiB,
            "an odd maximum caps the aligned target at the largest supported even value");

        Settings = {512, 16384, 200};
        Target = NanaBox::SelectDynamicMemoryTarget(Settings, 633,
            633 * TestMiB, 0, "boot-a", History);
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
    TestUpwardSizingAndBounds();
    TestTwoMiBQuantizationAndOddAssignments();
    TestDownwardHysteresisAndEpochReset();
    TestInvalidOrStaleSamplesDoNotChangeAssignment();
    std::cout << Cases << " dynamic-memory policy checks; " << Failures << " failed\n";
    return Failures ? 1 : 0;
}


