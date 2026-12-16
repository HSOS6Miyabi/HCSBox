// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox
{
    inline bool GuestFilesystemCatalogActionAvailable(std::string_view action, bool busy,
        bool fresh, bool selected, std::string_view phase) noexcept
    {
        if(busy)return false;
        if(action=="List")return true;
        if(!fresh||!selected||phase=="NeedsProvisioning")return false;
        if(action=="Mount")return phase!="Ready";
        if(action=="Unmount")return phase!="Unmounted";
        return action=="Open"&&phase=="Ready";
    }
}
