// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestMaintenanceViewState.h"
#include <cassert>

int main()
{
    using NanaBox::RetainGuestMaintenanceWait;

    // Successful acceptance (including legacy agents) and Query Busy can
    // arrive while a view is unloaded. The presentation guard follows this
    // latch, so reopening the same control cannot discard known pending work.
    auto awaiting = RetainGuestMaintenanceWait(false, true, true, false, false);
    assert(awaiting);

    // A later response that is obsolete for presentation does not clear
    // the latch even if it reports completion (a current Query owns clearing).
    assert(RetainGuestMaintenanceWait(awaiting, true, false, false, false));
    assert(RetainGuestMaintenanceWait(awaiting, false, false, false, false));

    // Neither a successful settled result nor incomplete query parsing can
    // establish new pending work without an explicit retained receipt.
    assert(!RetainGuestMaintenanceWait(false, true, false, false, false));
    assert(!RetainGuestMaintenanceWait(false, false, true, false, false));
    assert(!RetainGuestMaintenanceWait(false, false, false, false, false));

    // Independent receipt and unconfirmed evidence stays sticky on failure.
    assert(RetainGuestMaintenanceWait(false, false, false, true, false));
    assert(RetainGuestMaintenanceWait(false, false, false, false, true));
}
