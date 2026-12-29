// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    // Positive result evidence belongs to the outstanding operation, even when
    // the control's presentation revision has changed. An unsuccessful read
    // does not establish pending work, and a stale completion never clears it.
    constexpr bool RetainGuestMaintenanceWait(
        bool previouslyAwaiting, bool successfulResult, bool reportedPending,
        bool maintenanceUnconfirmed, bool receiptPending) noexcept
    {
        return previouslyAwaiting || (successfulResult && reportedPending) ||
            maintenanceUnconfirmed || receiptPending;
    }
}
