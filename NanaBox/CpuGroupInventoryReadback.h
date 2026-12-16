// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    constexpr bool CpuGroupInventoryActionAvailable(bool busy,bool closed,bool fresh,
        bool mutationUnverified,bool selectionReady) noexcept
    {
        return !busy&&!closed&&fresh&&!mutationUnverified&&selectionReady;
    }
    constexpr bool CpuGroupUnassignAvailable(bool busy,bool closed,bool hasEditor) noexcept
    { return !busy&&!closed&&hasEditor; }
}
