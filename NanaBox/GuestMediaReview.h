// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::GuestMediaReview
{
    enum class Operation { None, Mount, Eject };

    // Cache evidence can establish an exact owner acknowledgment, never
    // native attachment or absence. Eject leaves no positive unique receipt.
    constexpr bool CanResolve(Operation pending, bool sameRuntime, bool ownerRecord,
        bool exactStageAcknowledged) noexcept
    {
        return pending == Operation::Mount && sameRuntime && ownerRecord && exactStageAcknowledged;
    }
}
