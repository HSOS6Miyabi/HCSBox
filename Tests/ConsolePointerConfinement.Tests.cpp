// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ConsolePointerConfinement.h"

#include <iostream>
#include <stdexcept>

namespace
{
    unsigned Checks = 0;
    void Require(bool result, char const* name)
    {
        if (!result) throw std::runtime_error(name);
        ++Checks;
    }
}

int main()
{
    using namespace NanaBox::ConsolePointer;
    const ScreenRect Desktop{-1920, -180, 2560, 1440};

    auto centered = VisibleClip({320, 240, 960, 720}, {0, 90, 1280, 870}, Desktop);
    Require(centered == ScreenRect{320, 240, 960, 720}, "low-res centered image excludes matte and chrome");
    auto panned = VisibleClip({-100, -270, 1180, 690}, {160, 100, 800, 530}, Desktop);
    Require(panned == ScreenRect{160, 100, 800, 530}, "panned image excludes off-viewport pixels");
    auto mixed = VisibleClip({-1600, -250, -620, 840}, {-1710, -230, -900, 350}, Desktop);
    Require(mixed == ScreenRect{-1600, -180, -900, 350}, "clip limits on a negative-coordinate display");
    auto right = VisibleClip({2150, 1020, 2800, 2000}, {2110, 920, 2670, 1560}, Desktop);
    Require(right == ScreenRect{2150, 1020, 2560, 1440}, "visible desktop limits right and bottom");
    Require(!VisibleClip({10, 10, 40, 30}, {40, 10, 110, 50}, Desktop), "exclusive edge is empty");
    Require(!VisibleClip({10, 10, 40, 30}, {20, 50, 21, 50}, Desktop), "collapsed viewport is empty");
    Require(!VisibleClip({-3000, -10, -2500, 20}, {-3000, -20, -2500, 30}, Desktop), "off-screen image cannot confine");
    Require(!VisibleClip({10, 10, 40, 30}, {10, 10, 50, 50}, {0, 0, 0, 0}), "invalid desktop is empty");

    ClipLease lease;
    unsigned releases = 0;
    auto release = [&] { ++releases; return true; };
    Require(!lease.Active() && !lease.ReleaseIfOwned(panned, release) && releases == 0, "don't unclip before acquiring");
    lease.Record(*centered);
    Require(lease.Active() && lease.Matches(centered) && !lease.Matches(panned), "matching Win32 rectangle owns the lease");
    lease.Record(*panned);
    Require(!lease.Matches(centered) && lease.Matches(panned), "successful pan replaces previous rectangle");
    Require(!lease.ReleaseIfOwned(panned, [] { return false; }) && lease.Active(), "OS failure retains lease for retry");
    Require(lease.ReleaseIfOwned(panned, release) && !lease.Active() && releases == 1, "normal release requests OS unclip once");
    Require(!lease.ReleaseIfOwned(panned, release) && releases == 1, "repeated teardown is a no-op");
    lease.Record(*panned);
    Require(!lease.ReleaseIfOwned(mixed, release) && !lease.Active() && releases == 1, "do not release another foreground clip");
    lease.Record(*mixed);
    Require(!lease.ReleaseIfOwned({}, release) && lease.Active() && releases == 1, "no release without current clip readback");
    Require(lease.ReleaseIfOwned(mixed, release) && !lease.Active() && releases == 2, "later readback restores safe release");

    std::cout << Checks << " console pointer confinement checks passed\n";
}
