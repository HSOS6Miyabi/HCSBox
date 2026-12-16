// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestMaintenanceQueryPolicy.h"
#include <cassert>
#include <string_view>

int main()
{
    using NanaBox::GuestMaintenanceQueryPolicy::Unavailable;
    unsigned probes=0;
    auto check=[&](const char* missing,bool effective)
    {
        return Unavailable([&]{return missing;},[&](const char* unit){
            assert(std::string_view(unit)=="nanabox-guest-maintenance@00000000000000000000000000000000.service");
            ++probes;return effective;
        });
    };
    for(auto reason:{"UnsupportedInstall","PythonMissing","ManagerUnavailable","MaintenanceUnitMissing","InstalledFilesInvalid"})
        assert(std::string_view(check(reason,false))==reason);
    assert(probes==0);
    assert(std::string_view(check(nullptr,false))=="MaintenanceUnitNotEffective");
    assert(check(nullptr,true)==nullptr&&probes==2);
}
