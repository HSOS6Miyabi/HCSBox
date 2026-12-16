// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::SerialRelayPowerPolicy
{
    // The local console and the background worker use the same input policy.
    // Keep the downstream relay available to report status while suspended.
    constexpr bool ShouldSuspend(bool known,bool running,bool paused,bool powerTransition) noexcept
    {
        return !known||!running||paused||powerTransition;
    }
}
