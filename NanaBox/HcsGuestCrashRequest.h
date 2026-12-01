// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"

namespace NanaBox::HcsGuestCrash
{
    enum class Action { Inspect, Crash };
    struct Request { Action Operation=Action::Inspect;std::string RuntimeId;std::uint64_t ExpectedRevision=0;bool Confirmed=false; };
    inline Request Parse(nlohmann::json const& value)
    {
        if(!value.is_object()||value.dump().size()>2048||!value.at("Version").is_number_integer()||value.at("Version")!=1)
            throw std::invalid_argument("Invalid guest crash request");
        Request result;result.RuntimeId=CanonicalNativeCheckpointId(value.at("ExpectedRuntimeId").get<std::string>());
        auto action=value.at("Action").get<std::string>();std::set<std::string> allowed{"Version","Action","ExpectedRuntimeId"};
        if(action=="Crash")
        {
            result.Operation=Action::Crash;allowed.emplace("ExpectedRevision");allowed.emplace("ConfirmGuestCrash");
            auto const& revision=value.at("ExpectedRevision");
            if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))
                throw std::invalid_argument("Invalid guest crash revision");
            result.ExpectedRevision=revision.get<std::uint64_t>();
            if(!value.at("ConfirmGuestCrash").is_boolean()||!value.at("ConfirmGuestCrash").get<bool>())
                throw std::invalid_argument("Explicit guest crash confirmation is required");
            result.Confirmed=true;
        }
        else if(action!="Inspect")throw std::invalid_argument("Select Inspect or Crash");
        for(auto const& [key,item]:value.items())if(!allowed.count(key))throw std::invalid_argument("Unexpected guest crash field");
        return result;
    }
}
