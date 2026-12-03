// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox::WcowGuestNetworking
{
using Json=nlohmann::json;
inline constexpr char SourceRevision[]="d2eb0783cbd0beeb7e4060b69dd4230fc3548280";
inline void Require(bool value,char const* reason){if(!value)throw std::runtime_error(reason);}
inline std::string Guid(Json const& value)
{Require(value.is_string(),"Expected a GUID");auto key=HcnNetworkOwnership::GuidKey(value.get<std::string>());Require(!key.empty(),"Expected a nonzero GUID");return key;}
inline std::uint64_t Number(Json const& value,std::uint64_t maximum=(std::numeric_limits<std::uint64_t>::max)())
{Require(value.is_number_integer()&&(value.is_number_unsigned()||value.get<std::int64_t>()>=0),"Expected an unsigned integer");auto n=value.get<std::uint64_t>();Require(n<=maximum,"Integer exceeds bound");return n;}
inline void Text(Json const& value,std::size_t maximum=4096)
{Require(value.is_string(),"Expected text");auto const& s=value.get_ref<std::string const&>();Require(!s.empty()&&s.size()<=maximum&&s.find('\0')==s.npos,"Invalid bounded text");}
inline void ParentIdentity(Json const& value)
{
    Require(value.is_object()&&value.size()==6,"Invalid protected parent identity");
    for(auto field:{"ManagedId","KernelId"})(void)Guid(value.at(field));
    Require(value.at("NamespaceId").is_string(),"Invalid derived HCS naming scope");
    if(value.at("NamespaceId")!="")(void)Guid(value.at("NamespaceId"));
    // Empty is only the service-derived explicit Global HCS scope. HCN host
    // and guest namespace identities below always remain nonzero GUIDs.
    Text(value.at("OwnerSid"),184);Text(value.at("NativeOwner"));auto const& i=value.at("Instance");
    Require(i.is_object()&&i.size()==4,"Invalid exact parent instance");(void)Guid(i.at("RuntimeId"));
    Require(Number(i.at("ProcessId"),UINT32_MAX)>0&&Number(i.at("ProcessCreationTime"))>0&&Number(i.at("Generation"))>0,"Invalid parent process/creation/generation identity");
}
inline Json Project(Json const& source,std::initializer_list<char const*> fields)
{Require(source.is_object(),"Invalid native HCN properties");Json value=Json::object();for(auto field:fields)if(source.contains(field))value[field]=source.at(field);return value;}
inline Json Namespace(Json const& source,std::string const& expected,std::set<std::string> const& endpointIds)
{
    Require(Guid(source.at("ID"))==expected&&source.at("Type")=="Host","Expected a managed host namespace");
    auto result=Project(source,{"ID","NamespaceId","Type","Resources","SchemaVersion"});result["ID"]=expected;
    auto resources=source.value("Resources",Json::array());Require(resources.is_array()&&resources.size()<=32,"Invalid namespace membership");
    std::set<std::string> found;Json members=Json::array();
    for(auto const& resource:resources)
    {
        Require(resource.at("Type")=="Endpoint","A guest mapping cannot import an implicit container/foreign resource");
        auto id=Guid(resource.at("Data").at("ID"));Require(found.emplace(id).second,"Duplicate endpoint membership");
        members.push_back({{"Type","Endpoint"},{"Data",{{"ID",id}}}});
    }
    Require(found==endpointIds,"Select the entire owned namespace endpoint membership");
    std::sort(members.begin(),members.end(),[](Json const& left,Json const& right){return left.at("Data").at("ID").get<std::string>()<right.at("Data").at("ID").get<std::string>();});
    result["Resources"]=members;
    if(result.contains("NamespaceId"))(void)Number(result.at("NamespaceId"),UINT32_MAX);
    auto const& schema=result.at("SchemaVersion");Require(Number(schema.at("Major"),UINT32_MAX)==2,"Unsupported HCN namespace schema");(void)Number(schema.at("Minor"),UINT32_MAX);
    return result;
}
inline Json Endpoint(Json const& source,std::string const& expectedNamespace)
{
    auto id=Guid(source.at("ID"));Require(Guid(source.at("HostComputeNamespace"))==expectedNamespace,"Endpoint namespace association changed");
    (void)Guid(source.at("HostComputeNetwork"));Text(source.at("MacAddress"),32);
    auto flags=source.value("Flags",Json(0));Require((Number(flags,UINT32_MAX)&1u)==0,"Remote endpoints cannot be attached to a local parent VM");
    auto result=Project(source,{"ID","Name","HostComputeNetwork","HostComputeNamespace","Policies","IpConfigurations","Dns","Routes","MacAddress","Flags","SchemaVersion"});
    result["ID"]=id;result["HostComputeNamespace"]=expectedNamespace;
    result["HostComputeNetwork"]=Guid(source.at("HostComputeNetwork"));
    // Health/telemetry/version metadata change during hot-add. Only typed HCN
    // configuration participates in the CAS and is forwarded to inbox GCS.
    for(auto field:{"Policies","IpConfigurations","Routes"})if(result.contains(field))Require(result.at(field).is_array(),"Invalid endpoint configuration list");
    if(result.contains("Dns"))Require(result.at("Dns").is_object(),"Invalid endpoint DNS configuration");
    return result;
}
struct Nic {std::string AdapterId;Json Endpoint;};
struct Admission
{
    Json Parent;
    std::string ParentEpoch,Child,Epoch,Receipt,GuestNamespaceId;
    Json NetworkIntent,NamespaceSettings;
    std::vector<Nic> Nics;
};
inline Json Identity(Admission const& a)
{
    Json nics=Json::array();for(auto const& nic:a.Nics)nics.push_back({{"AdapterId",nic.AdapterId},{"Endpoint",nic.Endpoint}});
    return {{"Parent",a.Parent},{"ParentEpoch",a.ParentEpoch},{"Child",a.Child},{"Epoch",a.Epoch},{"Receipt",a.Receipt},
        {"GuestNamespaceId",a.GuestNamespaceId},{"NetworkIntent",a.NetworkIntent},{"NamespaceSettings",a.NamespaceSettings},{"Nics",nics}};
}
inline void Validate(Admission const& a)
{
    ParentIdentity(a.Parent);Text(a.ParentEpoch);for(auto const& id:{a.Child,a.Epoch,a.Receipt,a.GuestNamespaceId})Require(Guid(id)==id,"Expected canonical owned identities");
    Require(a.NetworkIntent.is_object()&&a.NetworkIntent.size()==4&&Guid(a.NetworkIntent.at("NamespaceId"))==a.GuestNamespaceId,"Network selection changed");
    Require(a.NetworkIntent.at("EndpointIds").is_array()&&a.NetworkIntent.at("DnsSearchList").is_array()&&a.NetworkIntent.at("DnsSearchList").size()<=8&&a.NetworkIntent.at("AllowUnqualifiedDnsQuery").is_boolean(),"Invalid typed networking intent");
    for(auto const& suffix:a.NetworkIntent.at("DnsSearchList"))Text(suffix,253);
    Require(!a.Nics.empty()&&a.Nics.size()<=32,"Select 1 through 32 owned endpoints");std::set<std::string> ids,adapters;
    for(auto const& nic:a.Nics)
    {
        Require(Guid(nic.AdapterId)==nic.AdapterId&&adapters.emplace(nic.AdapterId).second,"Duplicate or noncanonical reserved adapter ID");
        auto endpoint=Endpoint(nic.Endpoint,a.GuestNamespaceId);Require(endpoint.dump().size()<=65536,"Endpoint projection exceeds native request bound");Require(endpoint==nic.Endpoint,"Endpoint is not the exact typed native projection");
        Require(ids.emplace(Guid(endpoint.at("ID"))).second,"Duplicate endpoint");
    }
    std::set<std::string> selected;for(auto const& id:a.NetworkIntent.at("EndpointIds"))Require(selected.emplace(Guid(id)).second,"Duplicate selected endpoint");
    Require(selected==ids,"Selected endpoint set changed");
    Require(Namespace(a.NamespaceSettings,a.GuestNamespaceId,ids)==a.NamespaceSettings,"Namespace is not the exact typed native projection");
}
inline void VerifyGuestCapability(Admission const& a,Json const& proof)
{
    Require(proof.at("Parent")==a.Parent&&proof.at("ParentEpoch")==a.ParentEpoch&&proof.at("InvocationAdmitted")==true,"GCS admission belongs to another parent creation epoch");
    auto const& gc=proof.at("GuestConnectionInfo");Require(Number(gc.at("ProtocolVersion"),UINT32_MAX)==4,"Unsupported inbox GCS protocol");
    auto const& cap=gc.at("GuestDefinedCapabilities");
    Require(cap.contains("NamespaceAddRequestSupported")&&cap.at("NamespaceAddRequestSupported").is_boolean()&&cap.at("NamespaceAddRequestSupported").get<bool>(),"The real guest did not advertise NetworkNamespace Add support");
    bool schema=false;for(auto const& version:gc.at("SupportedSchemaVersions"))
        if(Number(version.at("Major"),UINT32_MAX)==2&&Number(version.at("Minor"),UINT32_MAX)>=1)schema=true;
    Require(schema,"Guest did not negotiate HCS 2.1 request support");
}
struct Effect {std::string Kind;Json Request;};
inline Json Guest(std::string const& type,std::string const& action,Json const& settings)
{return {{"GuestRequest",{{"ResourceType",type},{"RequestType",action},{"Settings",std::move(settings)}}}};}
inline Json GuestNic(std::string const& id,std::string const& action,Json const& endpoint=nullptr)
{
    Json settings={{"AdapterId",id},{"RequestType",action}};if(!endpoint.is_null())settings["Settings"]=endpoint;
    return Guest("Network",action=="Remove"?"Remove":"Add",settings);
}
inline Json HostNic(Nic const& nic,std::string const& action)
{return {{"ResourcePath","VirtualMachine/Devices/NetworkAdapters/"+nic.AdapterId},{"RequestType",action},
    {"Settings",{{"EndpointId",nic.Endpoint.at("ID")},{"MacAddress",nic.Endpoint.at("MacAddress")}}}};}
inline std::vector<Effect> AddPlan(Admission const& a)
{
    Validate(a);std::vector<Effect> plan={{"GuestNamespaceAdd",Guest("NetworkNamespace","Add",a.NamespaceSettings)}};
    for(auto const& nic:a.Nics)
    {
        plan.push_back({"GuestNicPreAdd",GuestNic(nic.AdapterId,"PreAdd",nic.Endpoint)});
        plan.push_back({"HostNicAdd",HostNic(nic,"Add")});
        plan.push_back({"GuestNicFinalize",GuestNic(nic.AdapterId,"Add")});
    }
    return plan;
}
// Cleanup is derived from an acknowledged add prefix, not blindly inverted:
// guest PreAdd and final Add share one guest Remove, then host NIC Remove.
inline std::vector<Effect> CleanupPlan(Admission const& a,std::size_t acknowledged)
{
    auto add=AddPlan(a);Require(acknowledged<=add.size(),"Invalid acknowledged effect prefix");std::vector<Effect> plan;
    for(std::size_t n=a.Nics.size();n>0;--n)
    {
        auto start=1+(n-1)*3;auto const& nic=a.Nics[n-1];
        if(acknowledged>start)plan.push_back({"GuestNicRemove",GuestNic(nic.AdapterId,"Remove")});
        if(acknowledged>start+1)plan.push_back({"HostNicRemove",HostNic(nic,"Remove")});
    }
    if(acknowledged)plan.push_back({"GuestNamespaceRemove",Guest("NetworkNamespace","Remove",a.NamespaceSettings)});
    return plan;
}
inline void VerifyChildIntent(Admission const& a,Json const& intent,bool forMapping)
{
    Require(intent.at("ChildId")==a.Child&&intent.at("ChildEpoch")==a.Epoch&&intent.at("Parent")==a.Parent&&intent.at("MountReceiptId")==a.Receipt,"Protected child dependency belongs to another parent/runtime/receipt");
    auto phase=intent.at("Phase").get<std::string>();Require(phase=="Pending"||phase=="Live"||phase=="Absent"||phase=="Uncertain","Child dependency was released");
    if(forMapping)Require(intent.at("Action")=="Create"&&phase=="Pending","Network mapping requires the durable pending child Create intent");
}
inline Json MappingProof(Admission const& a,Json const& state)
{
    auto plan=AddPlan(a);
    Require(state.at("Identity")==Identity(a)&&state.at("Phase")=="Mapped"&&state.at("Pending").is_null()&&Number(state.at("Applied"))==plan.size(),"Guest network mapping is not completely acknowledged");
    return {{"Kind","InboxGcsNetworkNamespaceAddAcknowledged"},{"SourceRevision",SourceRevision},{"Identity",Identity(a)},
        {"GuestNamespaceId",a.GuestNamespaceId},{"AcknowledgedSteps",plan.size()},{"GuestInventoryQueried",false}};
}
}
