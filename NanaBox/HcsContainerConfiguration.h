// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerCatalog.h"
#include "HcsContainerTypedOptions.h"
#include "HcsHostedSystemSelection.h"
#include "HcsContainerScope.h"
#include <initializer_list>
#include <optional>

namespace NanaBox::HcsContainers
{
using Json=nlohmann::json;
inline std::string Id(Json const& value)
{auto text=value.get<std::string>();if(CanonicalNativeCheckpointId(text)!=text)throw winrt::hresult_invalid_argument();return text;}
inline void Fields(Json const& value,std::initializer_list<char const*> names)
{if(!value.is_object()||value.size()!=names.size())throw winrt::hresult_invalid_argument();for(auto name:names)if(!value.contains(name))throw winrt::hresult_invalid_argument();}
enum class ContainerExecution {ProcessIsolated,Hosted};
struct HcsContainerConfiguration
{
    std::string NamespaceId,WritableLayerId,SandboxId;
    std::vector<std::string> LayerIds;
    std::uint64_t MemoryMB=0;
    ContainerOptions::Options Options;
    ContainerExecution Execution=ContainerExecution::ProcessIsolated;
    std::optional<HostedSystems::Selection> Hosting;
    bool IsHosted()const noexcept{return Execution==ContainerExecution::Hosted;}
    static HcsContainerConfiguration Parse(Json const& value)
    {
        HcsContainerConfiguration result;Json storage;
        if(value.contains("Version"))
        {
            Fields(value,{"Version","Scope","Execution","Storage","MemoryMB","Options"});
            if(value.at("Version")!=2)throw winrt::hresult_invalid_argument();
            result.NamespaceId=HcsContainerScopes::Read(value);
            auto execution=value.at("Execution").get<std::string>();storage=value.at("Storage");
            if(execution=="ProcessIsolated")
            {
                Fields(storage,{"Kind","LayerIds","WritableLayerId"});
                if(storage.at("Kind")!="WritableLayer")throw winrt::hresult_invalid_argument();
                result.WritableLayerId=Id(storage.at("WritableLayerId"));
            }
            else if(execution=="Hosted")
            {
                Fields(storage,{"Kind","LayerIds","SandboxId","Parent"});
                if(storage.at("Kind")!="WcowSandbox")throw winrt::hresult_invalid_argument();
                result.Execution=ContainerExecution::Hosted;result.SandboxId=Id(storage.at("SandboxId"));
                result.Hosting=HostedSystems::Selection::Parse(storage.at("Parent"));
            }
            else throw winrt::hresult_invalid_argument();
            result.Options=ContainerOptions::Parse(value.at("Options"));
        }
        else
        {
            // Legacy schema is exactly four or five fields, always process isolated.
            if(value.contains("Options"))Fields(value,{"NamespaceId","LayerIds","WritableLayerId","MemoryMB","Options"});
            else Fields(value,{"NamespaceId","LayerIds","WritableLayerId","MemoryMB"});
            result.WritableLayerId=Id(value.at("WritableLayerId"));storage=value;
            result.NamespaceId=HcsContainerScopes::Read(value);
            if(value.contains("Options"))result.Options=ContainerOptions::Parse(value.at("Options"));
        }
        if(result.IsHosted()&&result.Options.Mappings.Configured())throw winrt::hresult_invalid_argument(L"Hosted mapped resources require a real guest mapping authority.");
        auto const& layers=storage.at("LayerIds");
        if(!layers.is_array()||layers.empty()||layers.size()>128)throw winrt::hresult_invalid_argument();
        std::set<std::string> unique{result.IsHosted()?result.SandboxId:result.WritableLayerId};
        for(auto const& item:layers){auto id=Id(item);if(!unique.emplace(id).second)throw winrt::hresult_invalid_argument();result.LayerIds.push_back(id);}
        result.MemoryMB=HcsLayers::Unsigned(value.at("MemoryMB"));
        if(result.MemoryMB<64||result.MemoryMB>1048576)throw winrt::hresult_invalid_argument();return result;
    }
    Json Describe()const
    {
        if((IsHosted()&&(!Hosting||!WritableLayerId.empty()||SandboxId.empty()))||
            (!IsHosted()&&(Hosting||!SandboxId.empty()||WritableLayerId.empty())))throw winrt::hresult_invalid_argument();
        Json storage=IsHosted()?Json{{"Kind","WcowSandbox"},{"LayerIds",LayerIds},{"SandboxId",SandboxId},{"Parent",Hosting->Describe()}}:
            Json{{"Kind","WritableLayer"},{"LayerIds",LayerIds},{"WritableLayerId",WritableLayerId}};
        Json scope=NamespaceId.empty()?Json{{"Kind","Global"}}:Json{{"Kind","Scoped"},{"NamespaceId",NamespaceId}};
        return {{"Version",2},{"Scope",std::move(scope)},{"Execution",IsHosted()?"Hosted":"ProcessIsolated"},
            {"Storage",std::move(storage)},{"MemoryMB",MemoryMB},{"Options",ContainerOptions::Describe(Options)}};
    }
    // Sandboxes have an independent protected catalog/reference lifecycle.
    std::vector<std::string> Resources()const
    {auto ids=LayerIds;if(!IsHosted())ids.push_back(WritableLayerId);return ids;}
};
}
