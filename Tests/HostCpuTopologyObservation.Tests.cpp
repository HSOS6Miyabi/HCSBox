// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HostCpuTopologyObservation.h"
#include <nlohmann/json.hpp>
#include <cassert>
#include <limits>

int main()
{
    using NanaBox::HostCpuTopologyObservation::ReadOrdinal;
    using Json=nlohmann::json;
    constexpr auto max=(std::numeric_limits<std::uint32_t>::max)();
    Json host={{"NodeNumber",0},{"CoreId",max},{"PackageId",2}};
    assert(ReadOrdinal(host,"NodeNumber",255)==0);
    assert(ReadOrdinal(host,"CoreId",max)==max);
    assert(ReadOrdinal(host,"PackageId",max)==2);
    assert(!ReadOrdinal(host,"Unreported",max));
    assert(!ReadOrdinal(Json::array(),"CoreId",max));
    for(auto invalid:{Json(-1),Json(256u),Json(true),Json(1.0),Json("0"),Json(nullptr)})
    {
        host["NodeNumber"]=invalid;
        assert(!ReadOrdinal(host,"NodeNumber",255));
    }
    host["NodeNumber"]=255u;
    assert(ReadOrdinal(host,"NodeNumber",255)==255);
    host["CoreId"]=std::uint64_t{max}+1;
    assert(!ReadOrdinal(host,"CoreId",max));
}
