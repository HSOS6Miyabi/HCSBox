// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::GuestMaintenanceQueryPolicy
{
    inline constexpr char ProbeInstance[] =
        "nanabox-guest-maintenance@00000000000000000000000000000000.service";

    template<class Prerequisites,class EffectiveUnit>
    const char* Unavailable(Prerequisites prerequisites,EffectiveUnit effectiveUnit)
    {
        if(auto reason=prerequisites())return reason;
        return effectiveUnit(ProbeInstance)?nullptr:"MaintenanceUnitNotEffective";
    }
}
