// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include <set>

namespace NanaBox::WcowSandbox
{
using Json=nlohmann::json;
inline void Id(std::string const& id)
{if(CanonicalNativeCheckpointId(id)!=id)throw winrt::hresult_invalid_argument();}
struct Effect {std::string Kind;Json Data;};
inline std::vector<Effect> PureEffects(std::string const& id,std::vector<std::string> const& parents)
{
    Id(id);if(parents.empty()||parents.size()>128)throw winrt::hresult_invalid_argument();
    std::set<std::string> seen;
    for(auto const& p:parents){Id(p);if(p==id||!seen.insert(p).second)throw winrt::hresult_invalid_argument();}
    return {{"PinParents",parents},{"CreateOwnedDirectory",{{"Id",id}}},
        {"CreateSandboxLayer",{{"Id",id},{"ParentsTopToBase",parents}}},{"InspectSandboxVhdx",{{"Id",id}}}};
}
inline Json StripVm(Json acl,std::string const& sid)
{
    Json aces=Json::array();size_t count=0;
    for(auto const& ace:acl.at("Aces"))
    {
        if(ace.at("Sid")!=sid){aces.push_back(ace);continue;}
        if(ace.at("Type")!=ACCESS_ALLOWED_ACE_TYPE||ace.at("Flags")!=0||!ace.at("Mask").get<DWORD>()||++count>4)
            throw winrt::hresult_access_denied();
    }
    if(!count)throw winrt::hresult_access_denied();acl["Aces"]=aces;return acl;
}
}
