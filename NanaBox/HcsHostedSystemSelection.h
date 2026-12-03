// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeControlProtocol.h"
#include "HcsNamespaceIdentity.h"

namespace NanaBox::HostedSystems
{
struct Selection
{
    std::string ManagedId;
    nlohmann::json Instance;
    static Selection Parse(nlohmann::json const& value)
    {
        if(!value.is_object()||value.size()!=2||!value.contains("ManagedId")||!value.contains("ExpectedInstance"))
            throw winrt::hresult_invalid_argument();
        Selection result{CanonicalNativeCheckpointId(value.at("ManagedId").get<std::string>()),value.at("ExpectedInstance")};
        (void)RuntimeControlDetail::ValidateInstance(result.Instance);return result;
    }
    nlohmann::json Describe()const{return {{"ManagedId",ManagedId},{"ExpectedInstance",Instance}};}
};
}
