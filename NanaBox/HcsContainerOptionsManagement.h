// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerManagement.h"

namespace NanaBox::ContainerOptions
{
struct Selection {std::string Id,Epoch;std::uint64_t Revision=0;};
struct ContainerRow {Selection Key;HcsContainers::HcsContainerConfiguration Configuration;std::string Phase,OperationId;};
struct NamespaceChoice {std::string Id;std::vector<std::string> Endpoints;bool Occupied=false;};
struct WritableChoice {std::string Id;std::vector<std::string> Parents;};
struct View
{
    std::uint64_t Revision=0;Support Host;bool HcnInventoryVerified=false;
    std::vector<ContainerRow> Containers;std::vector<NamespaceChoice> Networks;
    std::vector<std::pair<std::string,std::string>> ComputeNamespaces;
    std::vector<WritableChoice> WritableLayers;
    Json PipeExports=Json::array();std::uint64_t PipeExportRevision=0;
    std::vector<ContainerDevices::Choice> Devices;std::string DeviceInventoryStatus;
};
inline bool ProcessConfiguration(Json const& configuration)
{
    // Legacy four-field registrations are process isolated. The separate
    // HostedSystem discriminator must never enter this host-layer UI path.
    if(configuration.contains("Execution")&&configuration.at("Execution")!="ProcessIsolated")return false;
    return !configuration.contains("Hosting")||configuration.at("Hosting").is_null();
}
inline void RequireCredentialConsumerReleased(HcsLayers::Store& store,std::string const& id)
{
    auto path=store.RootPath()/L"ccg-consumers.json";
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {if(::GetLastError()==ERROR_FILE_NOT_FOUND)return;winrt::throw_last_error();}
    auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024),nullptr,false);
    Require(value.is_array(),"Credential consumer ownership is unavailable");
    for(auto const& row:value)if(row.at("ContainerId")==id)Require(row.at("Phase")=="Released","Release the retained credential consumer before changing container options");
}
inline View ReadView()
{
    ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");HcsLayers::Store store;
    auto owner=HcsContainers::CallerSid();auto catalog=HcsContainers::Catalog::Read(store);View view;view.Revision=catalog.Revision();
    try{view.Host=NativeSupport();}catch(...){}
    auto pipeExports=ReadPipeExports(store);view.PipeExportRevision=Unsigned(pipeExports.at("Revision"),UINT64_MAX);
    for(auto const& row:pipeExports.at("Exports"))if(row.at("OwnerSid")==owner)view.PipeExports.push_back(row);
    try{view.Devices=ContainerDevices::ReadChoices();view.DeviceInventoryStatus=view.Devices.empty()?"No started local interfaces with usable driver observations are available.":"Only Microsoft-documented present interface classes are selectable. Drivers remain device-dependent; HCS creation determines native acceptance.";}catch(...){view.DeviceInventoryStatus="Device inventory unavailable; refresh before selecting host devices.";}
    auto visible=catalog.Visible(owner);
    for(auto const& item:visible.at("Containers"))
    {
        if(!ProcessConfiguration(item.at("Configuration")))continue;
        auto journal=item.at("Journal");auto operation=journal.empty()?std::string():journal.back().at("OperationId").get<std::string>();
        view.Containers.push_back({{item.at("Id").get<std::string>(),item.at("Epoch").get<std::string>(),view.Revision},HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration")),item.at("Phase").get<std::string>(),std::move(operation)});
    }
    HcsNamespaceProfiles profiles;auto scopes=profiles.Execute({{"Action","HcsNamespaceProfiles"}});
    for(auto const& row:scopes.at("Profiles"))view.ComputeNamespaces.emplace_back(row.at("Id").get<std::string>(),row.at("Name").get<std::string>());
    auto layers=store.Read();
    for(auto const& row:layers.Snapshot().at("Layers"))if(row.at("Kind")=="Writable"&&row.at("Phase")=="Ready")
        view.WritableLayers.push_back({row.at("Id").get<std::string>(),row.at("Parents").get<std::vector<std::string>>()});
    try
    {
        NativeEndpointEffects effects(store);
        for(auto const& id:effects.Enumerate("Namespaces"))
        {
            if(!effects.Registered("Namespace",id))continue;
            auto ns=effects.QueryNamespace(id);if(ns.value("Type",std::string())!="Host")continue;
            NamespaceChoice choice{id,{},false};bool valid=true;
            if(!ns.contains("Resources")||!ns.at("Resources").is_array())continue;
            for(auto const& resource:ns.at("Resources"))
            {
                if(resource.at("Type")=="Container"){choice.Occupied=true;continue;}
                if(resource.at("Type")!="Endpoint"){valid=false;break;}
                auto endpoint=Guid(resource.at("Data").at("ID"));
                if(!effects.Registered("Endpoint",endpoint)){valid=false;break;}
                auto witness=NativeWitness(effects.QueryEndpoint(endpoint),endpoint,id);
                if(!effects.NetworkOwned(witness.NetworkId)){valid=false;break;}choice.Endpoints.push_back(endpoint);
            }
            if(valid&&!choice.Endpoints.empty()&&choice.Endpoints.size()<=32)view.Networks.push_back(std::move(choice));
        }
        view.HcnInventoryVerified=true;
    }
    catch(...){view.Networks.clear();view.HcnInventoryVerified=false;}
    return view;
}
inline void Configure(Selection const& selected,Options const& options,std::optional<Json> const& expectedDevices={})
{
    Validate(options);ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");HcsLayers::Store store;
    auto owner=HcsContainers::CallerSid();auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(selected.Revision);
    auto& item=catalog.Find(selected.Id,owner,selected.Epoch);
    Require(ProcessConfiguration(item.at("Configuration")),"Hosted containers use their separate owned lifecycle");
    Require(item.at("Phase")=="Registered"||item.at("Phase")=="Stopped","Only an inactive owned registration can change options");
    RequireCredentialConsumerReleased(store,selected.Id);
    HcsContainers::Native native;ContainerCCG::PrivateJson observed(native.Observe(item,item.at("RuntimeId")!=""));
    Require(observed.Value.is_null(),"The old native runtime must disappear before changing options");
    ReleaseAbsentMappings(item);
    ::NanaBox::HcnNamespaceContainers::MembershipStore(store).RetireExited(item);
    auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));config.Options=options;
    auto layers=store.Read();HcsContainers::Resources pins(store,layers,config,item,false);
    ContainerDevices::Authorize(store,selected.Id,owner,config.Describe(),config.Options.Extras,expectedDevices);
    // Publish the new desired config before acquiring/replacing endpoint leases.
    // Any failure is recovered by the existing non-replaying Recover operation.
    item["Configuration"]=config.Describe();auto nonce=catalog.Begin(item,"Configure");catalog.Publish(store);HRESULT result=S_OK;
    try{HcsContainers::References(store,layers,config,selected.Id,true,owner,HcsContainers::ContainerNativeIds(store,item));}
    catch(...){result=E_FAIL;}
    catalog.Complete(item,nonce,result,item.at("RuntimeId")==""?"Registered":"Stopped");catalog.Publish(store);
    if(FAILED(result))throw std::runtime_error("Container option references need explicit recovery");
}
inline void Register(View const& selected,std::string const& computeNamespace,std::string const& writableLayer,std::uint64_t memoryMB,Options const& options)
{
    auto writable=std::find_if(selected.WritableLayers.begin(),selected.WritableLayers.end(),[&](auto const& row){return row.Id==writableLayer;});
    Require(writable!=selected.WritableLayers.end(),"Select an owned writable layer from this view");
    Require(std::any_of(selected.ComputeNamespaces.begin(),selected.ComputeNamespaces.end(),[&](auto const& row){return row.first==computeNamespace;}),"Select a registered compute namespace");
    HcsContainers::HcsContainerConfiguration config;config.NamespaceId=computeNamespace;config.WritableLayerId=writableLayer;config.LayerIds=writable->Parents;config.MemoryMB=memoryMB;config.Options=options;
    Require(ProcessConfiguration(config.Describe()),"This manager registers process-isolated containers only");
    Json request{{"Version",1},{"Action","HcsContainerRegister"},{"ExpectedRevision",selected.Revision},{"Configuration",config.Describe()},{"Confirmed",true}};
    if(ContainerDevices::Requested(options.Extras))request["DeviceInventory"]=ContainerDevices::Capture(options.Extras,ContainerDevices::SnapshotOperations(selected.Devices));
    auto result=HcsContainers::Execute(request);
    Require(result.value("Success",false),"Container registration did not complete");
}
enum class Lifecycle { Create, Start, Stop, Terminate, Delete, Recover };
inline void Control(ContainerRow const& selected,Lifecycle action)
{
    Require(ProcessConfiguration(selected.Configuration.Describe()),"Hosted containers use their separate owned lifecycle");
    char const* name=nullptr;
    switch(action){case Lifecycle::Create:name="HcsContainerCreate";break;case Lifecycle::Start:name="HcsContainerStart";break;case Lifecycle::Stop:name="HcsContainerStop";break;
        case Lifecycle::Terminate:name="HcsContainerTerminate";break;case Lifecycle::Delete:name="HcsContainerDelete";break;case Lifecycle::Recover:name="HcsContainerRecover";break;}
    Require(name!=nullptr,"Unknown container lifecycle action");
    Json request{{"Version",1},{"Action",name},{"Id",selected.Key.Id},{"ExpectedEpoch",selected.Key.Epoch},{"ExpectedRevision",selected.Key.Revision},{"Confirmed",true}};
    if(action==Lifecycle::Recover)request["ExpectedOperationId"]=selected.OperationId;
    auto result=HcsContainers::Execute(request);Require(result.value("Success",false),"Owned container lifecycle did not complete");
}
}
