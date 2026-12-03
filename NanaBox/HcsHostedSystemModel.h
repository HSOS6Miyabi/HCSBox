// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerConfiguration.h"
#include "RuntimeControlProtocol.h"
#include "HcsHostedSystemSelection.h"
#include "HcsContainerCredentialGuard.h"
#include "HostedDeviceForwardingPlan.h"

namespace NanaBox::HostedSystems
{
using Json=nlohmann::json;
using HcsContainers::Id;
using HcsContainers::Fields;

// Construct only from protected service registration + authenticated worker
// status. No parser accepts Owner, KernelId, or NamespaceId from the UI.
struct ParentIdentity
{
    std::string ManagedId,OwnerSid,NamespaceId,KernelId,NativeOwner;
    Json Instance;
    void Validate()const
    {
        (void)Id(ManagedId);if(!NamespaceId.empty())(void)Id(NamespaceId);(void)Id(KernelId);
        (void)RuntimeControlDetail::ValidateInstance(Instance);
        if(OwnerSid.empty()||NativeOwner.empty())throw winrt::hresult_access_denied();
    }
    bool Same(ParentIdentity const& other)const
    {
        Validate();other.Validate();
        if(ManagedId!=other.ManagedId||OwnerSid!=other.OwnerSid||NamespaceId!=other.NamespaceId||
            KernelId!=other.KernelId||NativeOwner!=other.NativeOwner)return false;
        try{RuntimeControlDetail::RequireInstance(Instance,other.Instance);return true;}catch(...){return false;}
    }
    Json Describe()const
    {return {{"ManagedId",ManagedId},{"OwnerSid",OwnerSid},{"NamespaceId",NamespaceId},
        {"KernelId",KernelId},{"NativeOwner",NativeOwner},{"Instance",Instance}};}
    static ParentIdentity ReadProtected(Json const& value)
    {
        Fields(value,{"ManagedId","OwnerSid","NamespaceId","KernelId","NativeOwner","Instance"});
        ParentIdentity result{value.at("ManagedId"),value.at("OwnerSid"),value.at("NamespaceId"),
            value.at("KernelId"),value.at("NativeOwner"),value.at("Instance")};result.Validate();return result;
    }
};

inline void VerifyParentProperties(ParentIdentity const& expected,Json const& properties)
{
    expected.Validate();
    if(properties.value("SystemType",std::string())!="VirtualMachine"||
        properties.value("Owner",std::string())!=expected.NativeOwner||
        properties.value("State",std::string())!="Running"||
        Id(properties.at("RuntimeId"))!=Id(expected.Instance.at("RuntimeId"))||
        (properties.contains("Id")&&properties.at("Id")!=expected.KernelId))
        throw winrt::hresult_access_denied(L"The selected parent is not the running owned VM instance.");
}

// This is a resource-manager output, not user configuration. GuestPath values
// must originate in successful VSMB/SCSI/guest mount receipts for this epoch.
struct MountedLayer {std::string LayerId,NativeLayerId,GuestPath;};
struct MountedStorage
{
    ParentIdentity Parent;
    std::string ContainerId,ContainerEpoch,SandboxId,GuestRoot,MountReceiptId;
    std::vector<MountedLayer> Layers;
    void Validate(HcsContainers::HcsContainerConfiguration const& configuration,
        ParentIdentity const& parent,std::string const& child,std::string const& epoch)const
    {
        if(!Parent.Same(parent)||ContainerId!=child||ContainerEpoch!=epoch||
            !configuration.IsHosted()||configuration.NamespaceId!=parent.NamespaceId||SandboxId!=configuration.SandboxId||
            Layers.size()!=configuration.LayerIds.size())throw winrt::hresult_access_denied();
        (void)Id(MountReceiptId);(void)Id(ContainerId);(void)Id(ContainerEpoch);
        auto path=[](std::string const& p){if(p.empty()||p.size()>32768||p.find('\0')!=p.npos)
            throw winrt::hresult_invalid_argument();};
        path(GuestRoot);
        for(size_t i=0;i<Layers.size();++i)
        {if(Layers[i].LayerId!=configuration.LayerIds[i])throw winrt::hresult_access_denied();(void)Id(Layers[i].NativeLayerId);path(Layers[i].GuestPath);}
    }
};
struct GuestNetworkMapping
{
    ParentIdentity Parent;
    std::string Child,Epoch,Receipt,GuestNamespaceId;
    Json MappingProof;
};

// `prepared` remains the existing typed Resources/CCG result. Only storage is
// replaced by proven guest mounts; processor/network/HvSocket/CCG stay intact.
inline Json Document(Json const& prepared,HcsContainers::HcsContainerConfiguration const& configuration,
    ParentIdentity const& parent,MountedStorage const& mounted,std::string const& child,std::string const& epoch,
    std::optional<GuestNetworkMapping> const& network={},std::optional<Json> const& forwarding={})
{
    // Namespace extensions and mirror/class sharing require their own exact
    // guest contracts. DDA forwarding only exposes acknowledged guest instances.
    if(!configuration.Options.Extras.Extensions.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Hosted namespace extensions need a verified guest namespace provider.");
    Json guestDevices=Json::array();
    if(!configuration.Options.Extras.Devices.empty())
    {
        if(!forwarding)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"Prepare the selected devices in the owned utility VM before creating this hosted container.");
        auto const& proof=*forwarding;
        if(!proof.is_object()||proof.size()!=3||proof.at("Kind")!="WcowVPCIAndGuestLocationPathsAcknowledged")throw winrt::hresult_access_denied();
        auto a=HostedDeviceForwarding::ReadProtectedAdmission(proof.at("Identity"));
        if(a.Parent!=parent.Describe()||a.Child!=child||a.Epoch!=epoch||a.Receipt!=mounted.MountReceiptId||a.Devices.size()!=configuration.Options.Extras.Devices.size())throw winrt::hresult_access_denied();
        for(size_t i=0;i<a.Devices.size();++i)if(a.Devices[i].Selection!=ContainerExtras::Describe(configuration.Options.Extras.Devices[i]))throw winrt::hresult_access_denied();
        guestDevices=proof.at("AssignedDevices");if(!guestDevices.is_array()||guestDevices.empty()||guestDevices.size()>2048)throw winrt::hresult_access_denied();
        std::set<std::string> seen;
        for(auto const& d:guestDevices)
        {
            if(!d.is_object()||d.size()!=2||d.at("Type")!="DeviceInstance")throw winrt::hresult_access_denied();
            HostedDeviceForwarding::Text(d.at("LocationPath"),4096);
            if(!seen.emplace(VirtualPciFold(d.at("LocationPath").get<std::string>())).second)throw winrt::hresult_access_denied();
        }
    }
    else if(forwarding)throw winrt::hresult_invalid_argument();
    mounted.Validate(configuration,parent,child,epoch);
    if(!prepared.is_object()||!prepared.contains("Container")||prepared.contains("VirtualMachine")||
        prepared.contains("HostedSystem")||prepared.contains("HostingSystemId"))throw winrt::hresult_invalid_argument();
    ContainerCCG::PrivateJson result(prepared);
    ContainerCCG::PrivateJson container(std::move(result.Value.at("Container")));auto layers=Json::array();
    for(auto const& layer:mounted.Layers)layers.push_back({{"Id",layer.NativeLayerId},{"Path",layer.GuestPath}});
    if(!guestDevices.empty())container.Value["AssignedDevices"]=guestDevices;
    container.Value["Storage"]={{"Path",mounted.GuestRoot},{"Layers",layers}};
    if(configuration.Options.Network)
    {
        if(!network||!network->Parent.Same(parent)||network->Child!=child||network->Epoch!=epoch||
            network->Receipt!=mounted.MountReceiptId||network->MappingProof.is_null())throw winrt::hresult_access_denied();
        auto const& proof=network->MappingProof;auto const& identity=proof.at("Identity");
        if(proof.at("Kind")!="InboxGcsNetworkNamespaceAddAcknowledged"||proof.at("GuestNamespaceId")!=network->GuestNamespaceId||
            identity.at("Parent")!=parent.Describe()||identity.at("Child")!=child||identity.at("Epoch")!=epoch||
            identity.at("Receipt")!=mounted.MountReceiptId||identity.at("GuestNamespaceId")!=network->GuestNamespaceId||
            !identity.at("Nics").is_array()||identity.at("Nics").empty()||identity.at("Nics").size()>32||
            HcsLayers::Unsigned(proof.at("AcknowledgedSteps"))!=1+3*identity.at("Nics").size())
            throw winrt::hresult_access_denied();
        container.Value["Networking"]["Namespace"]=Id(network->GuestNamespaceId);
        container.Value["Networking"].erase("NetworkAdapters");
    }
    else if(network)throw winrt::hresult_invalid_argument();
    result.Value.erase("Container");result.Value["HostingSystemId"]=parent.KernelId;
    auto minor=ContainerExtras::SchemaMinor(configuration.Options.Extras);
    // Both schema declarations describe the same typed container contract.
    auto preparedMinor=HcsLayers::Unsigned(result.Value.at("SchemaVersion").at("Minor"));
    if(HcsLayers::Unsigned(result.Value.at("SchemaVersion").at("Major"))!=2)throw winrt::hresult_invalid_argument();
    minor=(std::max)(minor,static_cast<unsigned>(preparedMinor));
    result.Value["SchemaVersion"]={{"Major",2},{"Minor",minor}};
    result.Value["HostedSystem"]={{"SchemaVersion",{{"Major",2},{"Minor",minor}}}};
    result.Value["HostedSystem"]["Container"]=container.Release();
    return result.Release();
}
}
