// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerCatalog.h"
#include <initializer_list>

namespace NanaBox::HcsContainers
{
using Json = nlohmann::json;
inline std::string Id(Json const& value)
{
    auto text=value.get<std::string>();
    if(CanonicalNativeCheckpointId(text)!=text)throw winrt::hresult_invalid_argument();
    return text;
}
inline void Fields(Json const& value,std::initializer_list<char const*> names)
{
    if(!value.is_object()||value.size()!=names.size())throw winrt::hresult_invalid_argument();
    for(auto name:names)if(!value.contains(name))throw winrt::hresult_invalid_argument();
}
// Process-isolated Windows containers only. Resources are selected from the
// protected layer store; no native paths, arbitrary JSON, VM or HostedSystem
// settings, host processes, network endpoints or host mappings are accepted.
struct HcsContainerConfiguration
{
    std::string NamespaceId,WritableLayerId;
    std::vector<std::string> LayerIds;
    std::uint64_t MemoryMB=0;
    static HcsContainerConfiguration Parse(Json const& value)
    {
        Fields(value,{"NamespaceId","LayerIds","WritableLayerId","MemoryMB"});
        HcsContainerConfiguration result;
        result.NamespaceId=Id(value.at("NamespaceId"));
        result.WritableLayerId=Id(value.at("WritableLayerId"));
        auto const& layers=value.at("LayerIds");
        if(!layers.is_array()||layers.empty()||layers.size()>128)throw winrt::hresult_invalid_argument();
        std::set<std::string> unique{result.WritableLayerId};
        for(auto const& item:layers)
        {
            auto id=Id(item);if(!unique.emplace(id).second)throw winrt::hresult_invalid_argument();
            result.LayerIds.push_back(id);
        }
        result.MemoryMB=HcsLayers::Unsigned(value.at("MemoryMB"));
        if(result.MemoryMB<64||result.MemoryMB>1048576)throw winrt::hresult_invalid_argument();
        return result;
    }
    Json Describe()const
    {return {{"NamespaceId",NamespaceId},{"LayerIds",LayerIds},{"WritableLayerId",WritableLayerId},{"MemoryMB",MemoryMB}};}
    std::vector<std::string> Resources()const
    {auto ids=LayerIds;ids.push_back(WritableLayerId);return ids;}
};
}
