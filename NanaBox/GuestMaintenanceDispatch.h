// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    // The mutation can replace its own connection. Never retry it here.
    // A negative or missing response is not proof that the guest did not act.
    template<typename Dispatch, typename IsOriginalInstance>
    bool GuestMaintenanceAccepted(Dispatch dispatch, IsOriginalInstance isOriginalInstance) noexcept
    {
        try
        {
            return dispatch() && isOriginalInstance();
        }
        catch (...)
        {
            return false;
        }
    }
}
