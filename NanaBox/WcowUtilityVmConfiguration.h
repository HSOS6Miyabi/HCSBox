// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceIdentity.h"
#include "WcowUtilityVmPlan.h"

namespace NanaBox::WcowCreator
{
using Json=nlohmann::json;
struct Configuration
{
    bool Configured=false;
    std::string BaseLayerId;
    static Configuration Parse(Json const& value)
    {
        if(!value.is_object()||value.size()!=1||!value.contains("BaseLayerId"))throw winrt::hresult_invalid_argument();
        auto id=value.at("BaseLayerId").get<std::string>();
        if(CanonicalNativeCheckpointId(id)!=id)throw winrt::hresult_invalid_argument();
        return {true,std::move(id)};
    }
    Json Describe()const{return {{"BaseLayerId",BaseLayerId}};}
};
}
