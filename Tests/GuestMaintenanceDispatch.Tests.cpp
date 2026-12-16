// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestMaintenanceDispatch.h"

#include <cassert>
#include <stdexcept>

int main()
{
    using NanaBox::GuestMaintenanceReceiptState;
    using NanaBox::MatchGuestMaintenanceReceipt;
    constexpr auto id = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    constexpr auto previous = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static_assert(MatchGuestMaintenanceReceipt(id, "Upgrade", id, "Upgrade", "Success") ==
        GuestMaintenanceReceiptState::Success);
    static_assert(MatchGuestMaintenanceReceipt(id, "Uninstall", id, "Uninstall", "Failed") ==
        GuestMaintenanceReceiptState::Failed);
    static_assert(MatchGuestMaintenanceReceipt(id, "Uninstall", id, "Upgrade", "Success") ==
        GuestMaintenanceReceiptState::Unknown);
    static_assert(MatchGuestMaintenanceReceipt(id, "Upgrade", previous, "Upgrade", "Success") ==
        GuestMaintenanceReceiptState::Unknown);
    static_assert(MatchGuestMaintenanceReceipt(id, "Upgrade", id, "Upgrade", "Unknown") ==
        GuestMaintenanceReceiptState::Unknown);
    static_assert(MatchGuestMaintenanceReceipt(id, "Upgrade", id, "Upgrade", "Pending") ==
        GuestMaintenanceReceiptState::Unknown);
    static_assert(MatchGuestMaintenanceReceipt("../receipt", "Upgrade", "../receipt", "Upgrade", "Success") ==
        GuestMaintenanceReceiptState::Unknown);
    static_assert(MatchGuestMaintenanceReceipt("", "Upgrade", "", "Upgrade", "Success") ==
        GuestMaintenanceReceiptState::Unknown);
    int calls = 0, checks = 0;
    auto run = [&](bool reply, bool same, int fault) {
        return NanaBox::GuestMaintenanceAccepted(
            [&] {
                ++calls;
                if (fault == 1) throw std::runtime_error("lost or malformed reply");
                return reply;
            },
            [&] {
                ++checks;
                if (fault == 2) throw std::runtime_error("identity unavailable");
                return same;
            });
    };
    assert(run(true, true, 0));
    assert(calls == 1 && checks == 1);
    assert(!run(false, true, 0));
    assert(calls == 2 && checks == 1);
    assert(!run(true, true, 1));
    assert(calls == 3 && checks == 1);
    assert(!run(true, false, 0));
    assert(calls == 4 && checks == 2);
    assert(!run(true, true, 2));
    assert(calls == 5 && checks == 3);
}
