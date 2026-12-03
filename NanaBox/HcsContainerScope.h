// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include <stdexcept>
namespace NanaBox::HcsContainerScopes
{
// One scope decoder shared by the full container parser and HCN receipt
// selection. This extracts an HCS naming scope, never an HCN namespace ID.
inline std::string Read(nlohmann::json const& configuration)
{
    auto canonical=[](nlohmann::json const& value)
    {
        if(!value.is_string())throw std::invalid_argument("Invalid HCS naming scope");
        auto id=value.get<std::string>();
        if(id.empty()||HcnNetworkOwnership::GuidKey(id)!=id)throw std::invalid_argument("Expected canonical scoped HCS namespace");
        return id;
    };
    if(!configuration.is_object())throw std::invalid_argument("Invalid container configuration");
    if(!configuration.contains("Version"))return canonical(configuration.at("NamespaceId"));
    if(configuration.at("Version")!=2)throw std::invalid_argument("Unsupported container configuration version");
    auto const& scope=configuration.at("Scope");
    if(!scope.is_object()||!scope.contains("Kind"))throw std::invalid_argument("Explicit HCS scope is required");
    if(scope.at("Kind")=="Global"&&scope.size()==1)return {};
    if(scope.at("Kind")=="Scoped"&&scope.size()==2&&scope.contains("NamespaceId"))return canonical(scope.at("NamespaceId"));
    throw std::invalid_argument("Invalid explicit HCS naming scope");
}
}
