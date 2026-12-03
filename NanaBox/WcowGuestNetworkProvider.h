// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestNetworkNative.h"
#include "HcsHostedSystemDependencies.h"
#include "HcsContainerCatalog.h"
#include "HcsContainerOptionsNative.h"
#include "WcowGcsNativeQuery.h"

namespace NanaBox::WcowGuestNetworking
{
inline Json NetworkIntent(ContainerOptions::Networking const& network)
{
    ContainerOptions::Options options;options.Network=network;
    return ContainerOptions::Describe(options).at("Networking");
}
inline Admission ReadIdentity(Json const& value)
{
    Require(value.is_object()&&value.size()==9,"Invalid protected guest network identity");Admission a;
    a.Parent=value.at("Parent");a.ParentEpoch=value.at("ParentEpoch").get<std::string>();a.Child=value.at("Child").get<std::string>();
    a.Epoch=value.at("Epoch").get<std::string>();a.Receipt=value.at("Receipt").get<std::string>();
    a.GuestNamespaceId=value.at("GuestNamespaceId").get<std::string>();a.NetworkIntent=value.at("NetworkIntent");a.NamespaceSettings=value.at("NamespaceSettings");
    Require(value.at("Nics").is_array()&&value.at("Nics").size()<=32,"Invalid protected network adapters");
    for(auto const& nic:value.at("Nics"))
    {Require(nic.is_object()&&nic.size()==2,"Invalid reserved network adapter");a.Nics.push_back({nic.at("AdapterId").get<std::string>(),nic.at("Endpoint")});}
    Validate(a);Require(Identity(a)==value,"Protected network identity contains unknown authority");return a;
}
// The caller holds HostNetwork.Mutation -> shared HCS Store -> ParentLease gate
// for the lifetime of the provider. No constructor opens a second Store lock.
class Provider
{
    HcsLayers::Store& Store;
    HostedSystems::ParentLease& Parent;
    WcowGcsCapability::NativeEffects Gcs;
    std::function<Json()> CreationReader;
    NativeBackend Native;
    ProtectedJournal Log;
    Reservations Slots;
    Executor Run;
    static unsigned long HostBuild()
    {
        using Version=LONG(WINAPI*)(OSVERSIONINFOW*);auto version=reinterpret_cast<Version>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion"));
        OSVERSIONINFOW value{};value.dwOSVersionInfoSize=sizeof(value);Require(version&&version(&value)>=0,"Cannot establish the host request schema");return value.dwBuildNumber;
    }
    HcsContainers::HcsContainerConfiguration Configuration(std::string const& child,std::string const& epoch)
    {
        auto catalog=HcsContainers::Catalog::Read(Store);auto item=catalog.Find(child,Parent.Get().OwnerSid,epoch);
        auto configuration=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
        Require(configuration.IsHosted()&&configuration.Hosting&&configuration.NamespaceId==Parent.Get().NamespaceId&&configuration.Hosting->ManagedId==Parent.Get().ManagedId,"The protected container does not select this exact hosted parent");
        RuntimeControlDetail::RequireInstance(configuration.Hosting->Instance,Parent.Get().Instance);return configuration;
    }
    Json ChildIntent(std::string const& child)
    {auto dependencies=HostedSystems::Dependencies::Read(Store);return dependencies.Child(child);}
    void CheckAttachment(Json const& endpoint,bool initial)
    {
        if(!endpoint.contains("Health")||!endpoint.at("Health").is_object()||!endpoint.at("Health").contains("Extra"))return;
        auto const& extra=endpoint.at("Health").at("Extra");Require(extra.is_object(),"Endpoint association observation is malformed");
        if(extra.contains("VirtualMachine")&&extra.at("VirtualMachine")!="")
        {
            Require(!initial,"An endpoint with an existing VM association cannot be newly claimed");
            Require(Guid(extra.at("VirtualMachine"))==Guid(Parent.Get().Instance.at("RuntimeId")),"Endpoint is associated with another VM runtime");
        }
        if(extra.contains("SharedContainers"))Require(extra.at("SharedContainers").empty(),"Endpoint has an unproven shared container attachment");
    }
    void CheckOwnership(Admission const& a)
    {
        auto configuration=Configuration(a.Child,a.Epoch);
        Require(configuration.Options.Network&&NetworkIntent(*configuration.Options.Network)==a.NetworkIntent,"The protected container networking selection changed");
        ContainerOptions::NativeEndpointEffects effects(Store);
        ContainerOptions::RequireLease(effects,*configuration.Options.Network,a.Child,Parent.Get().OwnerSid);
        std::set<std::string> endpoints;
        for(auto const& nic:a.Nics)
        {
            auto id=Guid(nic.Endpoint.at("ID"));endpoints.emplace(id);
            Require(effects.Registered("Endpoint",id),"Endpoint registration no longer proves resource-manager origin");auto raw=effects.QueryEndpoint(id);
            Require(raw.value("Owner",std::string())=="NanaBox.ResourceManager","The native endpoint owner changed");
            CheckAttachment(raw,false);
            Require(effects.NetworkOwned(Guid(raw.at("HostComputeNetwork"))),"Endpoint network lost persistent ownership provenance");
            Require(Endpoint(raw,a.GuestNamespaceId)==nic.Endpoint,"Endpoint configuration changed after guest network admission");
        }
        Require(effects.Registered("Namespace",a.GuestNamespaceId),"Namespace registration changed");
        Require(Namespace(effects.QueryNamespace(a.GuestNamespaceId),a.GuestNamespaceId,endpoints)==a.NamespaceSettings,"Host namespace configuration/membership changed after admission");
    }
    void Check(Admission const& a,bool forMapping)
    {
        Validate(a);Parent.Check();Require(a.Parent==Parent.Get().Describe(),"Parent runtime identity changed");
        Require(HostBuild()>=17763,"AdapterId-based inbox GCS networking requires the RS5-or-newer host contract");
        VerifyGuestCapability(a,WcowGcsCapability::Admit(Gcs));
        VerifyChildIntent(a,ChildIntent(a.Child),forMapping);CheckOwnership(a);Slots.Check(a);Parent.Check();
    }
    HostedSystems::GuestNetworkMapping Mapping(Admission const& a)
    {
        auto proof=Run.Mapped(a);HostedSystems::GuestNetworkMapping result;
        result.Parent=Parent.Get();result.Child=a.Child;result.Epoch=a.Epoch;result.Receipt=a.Receipt;
        result.GuestNamespaceId=a.GuestNamespaceId;result.MappingProof=std::move(proof);return result;
    }
public:
    Provider(HcsLayers::Store& store,HostedSystems::ParentLease& parent,std::function<Json()> protectedCreationReader)
        :Store(store),Parent(parent),Gcs(parent,protectedCreationReader),CreationReader(std::move(protectedCreationReader)),
        Native(parent,[this](Admission const& a,bool mapping){Check(a,mapping);}),Log(store),Slots(store),Run(Native,Log)
    {if(!CreationReader)throw winrt::hresult_invalid_argument();}
    // The dependency intent with the same receipt must already be durable.
    Admission PrepareWithReceipt(std::string const& child,std::string const& epoch,
        ContainerOptions::Networking const& network,std::string const& receipt)
    {
        Parent.Check();Require(HostBuild()>=17763,"This host cannot use the AdapterId network request contract");
        auto configuration=Configuration(Guid(child),Guid(epoch));Require(configuration.Options.Network&&NetworkIntent(*configuration.Options.Network)==NetworkIntent(network),"Only the protected configured networking selection can be mapped");
        auto proof=WcowGcsCapability::Admit(Gcs);Admission a;a.Parent=Parent.Get().Describe();a.ParentEpoch=proof.at("ParentEpoch").get<std::string>();
        a.Child=Guid(child);a.Epoch=Guid(epoch);a.Receipt=Guid(receipt);a.GuestNamespaceId=Guid(network.NamespaceId);a.NetworkIntent=NetworkIntent(network);
        VerifyChildIntent(a,ChildIntent(a.Child),true);
        auto existing=Slots.Find(a.Receipt);
        if(!existing.is_null())
        {
            auto saved=ReadIdentity(existing.at("Identity"));
            Require(saved.Parent==a.Parent&&saved.ParentEpoch==a.ParentEpoch&&saved.Child==a.Child&&saved.Epoch==a.Epoch&&saved.NetworkIntent==a.NetworkIntent,"An existing receipt belongs to another network admission");
            Check(saved,true);return saved; // metadata observation only, no replay
        }
        ContainerOptions::NativeEndpointEffects effects(Store);ContainerOptions::RequireLease(effects,network,a.Child,Parent.Get().OwnerSid);
        std::set<std::string> endpoints;std::vector<Json> snapshots;
        for(auto const& id:network.EndpointIds)
        {auto raw=effects.QueryEndpoint(Guid(id));Require(raw.value("Owner",std::string())=="NanaBox.ResourceManager","Endpoint is not owned");CheckAttachment(raw,true);auto snapshot=Endpoint(raw,a.GuestNamespaceId);endpoints.emplace(Guid(snapshot.at("ID")));snapshots.push_back(std::move(snapshot));}
        // Same stable eth0-first ordering as hcsshim SetupNetworkNamespace.
        std::stable_sort(snapshots.begin(),snapshots.end(),[](Json const& left,Json const& right)
        {return left.value("Name",std::string()).ends_with("eth0")&&!right.value("Name",std::string()).ends_with("eth0");});
        for(auto const& endpoint:snapshots)a.Nics.push_back({HcsNamespaceIdentity::NewKernelId(),endpoint});
        a.NamespaceSettings=Namespace(effects.QueryNamespace(a.GuestNamespaceId),a.GuestNamespaceId,endpoints);
        Validate(a);VerifyGuestCapability(a,proof);Require(Identity(a).dump().size()<=2*1024*1024,"Network admission exceeds its protected identity bound");
        Slots.Reserve(a,CreationReader());Check(a,true);return a;
    }
    // Missing both records is a metadata proof that the executor never began:
    // every native operation requires a durable reservation and pending journal.
    // Access/parse/ownership errors propagate and are never treated as absent.
    bool HasReceipt(std::string const& receipt)
    {auto id=Guid(receipt);return !Log.Read(id).is_null()||!Slots.Find(id).is_null();}
    // Reads only provider-created protected metadata, never UI JSON.
    Admission ReadAdmission(std::string const& receipt)
    {
        auto id=Guid(receipt);auto state=Log.Read(id);Json identity;
        if(state.is_null())
        {auto reservation=Slots.Find(id);Require(!reservation.is_null(),"Network receipt was not reserved");identity=reservation.at("Identity");}
        else identity=state.at("Identity");
        auto a=ReadIdentity(identity);Require(a.Receipt==id&&a.Parent==Parent.Get().Describe(),"Network receipt belongs to another parent epoch");Parent.Check();
        if(state.is_null()||state.at("Phase")!="Released")Check(a,false);return a;
    }
    HostedSystems::GuestNetworkMapping Map(Admission const& a)
    {
        auto state=Log.Read(a.Receipt);
        if(!state.is_null())return Mapping(a); // returns only fully acknowledged Mapped; never resumes Pending/partial
        Run.Begin(a);return Mapping(a);
    }
    HostedSystems::GuestNetworkMapping ReadMapped(Admission const& a){return Mapping(a);}
    HostedSystems::GuestNetworkMapping ResumeAcknowledged(Admission const& a)
    {Run.ResumeAcknowledged(a);return Mapping(a);}
    void Release(Admission const& a,std::function<void()> requireExactChildAbsent)
    {
        Require(static_cast<bool>(requireExactChildAbsent),"Exact hosted child absence is required");requireExactChildAbsent();Parent.Check();
        Require(a.Parent==Parent.Get().Describe(),"Network cleanup belongs to another parent epoch");auto state=Log.Read(a.Receipt);
        if(state.is_null())
        {
            // Reserved but never journaled means no executor native call began.
            Slots.Check(a);Json empty={{"Version",1},{"Identity",Identity(a)},{"Phase","Released"},{"Applied",0},{"Pending",nullptr},{"CleanupIndex",0}};
            Log.Cas(a.Receipt,nullptr,empty);Slots.Release(a,empty);return;
        }
        if(state.at("Phase")!="Released")Run.Release(a,requireExactChildAbsent);
        requireExactChildAbsent();Slots.Release(a,Log.Read(a.Receipt));
    }
};
}
