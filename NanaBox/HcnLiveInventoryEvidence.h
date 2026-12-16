// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace NanaBox::HcnLiveInventoryEvidence
{
    enum class Result { RetiredSubscription, InvalidateTransport, RetryRead, InvalidateInventory, ApplyInventory };
    struct Ticket { std::uint64_t Subscription, Inventory, Notification; };

    constexpr unsigned ReadDelayMilliseconds(unsigned consecutiveFailures) noexcept
    {
        return 300u << (consecutiveFailures<6?consecutiveFailures:6);
    }

    constexpr Result Evaluate(Ticket request, Ticket current, bool connected, bool busy, bool listValid) noexcept
    {
        if(request.Subscription!=current.Subscription)return Result::RetiredSubscription;
        if(!connected)return Result::InvalidateTransport;
        if(busy||request.Inventory!=current.Inventory||request.Notification!=current.Notification)
            return Result::RetryRead;
        return listValid?Result::ApplyInventory:Result::InvalidateInventory;
    }
}
