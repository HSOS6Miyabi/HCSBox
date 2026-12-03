// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerScope.h"
#include "HcnNetworkOwnership.h"
#include <stdexcept>
#include <set>
#include <initializer_list>
#include <cstdint>

namespace NanaBox::HcnNamespaceContainers
{
using Json=nlohmann::json;
inline void Require(bool value,char const* message)
{if(!value)throw std::invalid_argument(message);}
inline void Fields(Json const& value,std::initializer_list<char const*> fields)
{
    Require(value.is_object()&&value.size()==fields.size(),"Unexpected namespace container request fields.");
    for(auto field:fields)Require(value.contains(field),"Missing namespace container request field.");
}
inline std::string Identity(Json const& value)
{
    Require(value.is_string(),"Expected an owned identity.");auto text=value.get<std::string>();
    Require(!text.empty()&&HcnNetworkOwnership::GuidKey(text)==text,"Expected a canonical nonzero owned identity.");return text;
}
inline void WireContainerId(Json const& value)
{
    // NamespaceContainerRequest.ContainerId is a STRING, not an endpoint GUID.
    // Preserve the exact provider-proven bytes; never fabricate a scope prefix.
    Require(value.is_string(),"Expected a native container ID string.");auto const& text=value.get_ref<std::string const&>();
    Require(!text.empty()&&text.size()<=4096&&text.find('\0')==text.npos,"Invalid native container ID string.");
}
inline Json Selection(Json const& item)
{
    return {{"Id",item.at("Id")},{"Epoch",item.at("Epoch")},{"KernelId",item.at("KernelId")},
        {"RuntimeId",item.at("RuntimeId")},{"HcsNamespaceId",HcsContainerScopes::Read(item.at("Configuration"))}};
}
inline void VerifyOwned(Json const& selected,Json const& current,Json const& observation,std::string const& caller)
{
    Fields(selected,{"Id","Epoch","KernelId","RuntimeId","HcsNamespaceId"});
    for(auto const& field:selected.items())
        if(field.key()!="HcsNamespaceId"||field.value()!="")(void)Identity(field.value());
    Require(selected==Selection(current),"The selected container incarnation changed; refresh inventory.");
    Require(current.at("OwnerSid")==caller,"The selected container belongs to another owner.");
    Require(current.at("Phase")=="Created"||current.at("Phase")=="Running","Select a live, settled owned container.");
    Require(observation.is_object()&&observation.at("SystemType")=="Container","The scoped HCS object is not a container.");
    Require(observation.at("Owner")=="NanaBox.Container."+Identity(current.at("Id"))+"."+Identity(current.at("Epoch")),"Native container owner/epoch mismatch.");
    Require(observation.at("RuntimeId")==current.at("RuntimeId"),"The native runtime incarnation changed.");
    Require(observation.at("ObservedHcsNamespaceId")==HcsContainerScopes::Read(current.at("Configuration")),"The native handle was opened in a different HCS naming scope.");
    if(observation.contains("Id"))Require(observation.at("Id")==current.at("KernelId"),"Native scoped kernel identity mismatch.");
    Require(observation.at("State")==current.at("Phase"),"Native container state changed; refresh inventory.");
}
struct NativeBinding
{
    bool Verified=false;
    std::string ContainerId,Reason="No provider-observed creation receipt exists for this exact scoped runtime.";
    std::string NamespaceId;
};
inline std::set<std::string> Members(Json const& properties)
{
    Require(properties.is_object(),"Invalid namespace properties.");std::set<std::string> result;
    auto resources=properties.value("Resources",Json::array());Require(resources.is_array()&&resources.size()<=4096,"Invalid namespace resources.");
    for(auto const& resource:resources)
    {
        Require(resource.is_object()&&resource.contains("Type")&&resource.at("Type").is_string(),"Invalid namespace resource type.");
        if(resource.at("Type")!="Container")continue;
        auto const& data=resource.at("Data");Require(data.is_object()&&data.contains("ID"),"Invalid native container membership data.");
        WireContainerId(data.at("ID"));Require(result.emplace(data.at("ID").get<std::string>()).second,"Duplicate native container membership.");
    }
    return result;
}
inline Json CreationReceipt(Json const& item,Json const& observation,Json const& before,Json const& after,std::string const& namespaceId)
{
    auto selection=Selection(item);VerifyOwned(selection,item,observation,item.at("OwnerSid").get<std::string>());
    Require(observation.contains("Id")&&observation.at("Id")==item.at("KernelId"),"HCS Basic.Id is required to establish a native namespace mapping.");
    Require(before.at("Type")=="Host"&&after.at("Type")=="Host","Expected an owned host namespace.");
    Require(HcnNetworkOwnership::GuidKey(before.at("ID").get<std::string>())==namespaceId&&before.at("ID")==after.at("ID"),"Namespace identity changed across creation.");
    auto oldMembers=Members(before),newMembers=Members(after);std::set<std::string> added;
    for(auto const& id:newMembers)if(!oldMembers.count(id))added.emplace(id);
    Require(added.size()==1&&*added.begin()==observation.at("Id").get<std::string>(),"Cannot prove the native HCN ContainerId from the HCS-created association; preserve the uncertain intent.");
    for(auto const& id:oldMembers)Require(newMembers.count(id)!=0,"Existing namespace membership changed during creation.");
    return {{"Selection",selection},{"OwnerSid",item.at("OwnerSid")},{"NamespaceId",namespaceId},
        {"ContainerId",*added.begin()},{"Phase","Bound"},{"Mapping","HcsNetworkingNamespaceCreationReadback"}};
}
inline NativeBinding BindingFromReceipt(Json const& receipt,Json const& item,Json const& observation,std::string const& caller)
{
    VerifyOwned(Selection(item),item,observation,caller);
    Require(receipt.at("Selection")==Selection(item)&&receipt.at("OwnerSid")==caller,"The retained namespace mapping belongs to another runtime epoch.");
    Require(receipt.at("Mapping")=="HcsNetworkingNamespaceCreationReadback","The native namespace mapping has no creation proof.");
    Require(receipt.at("Phase")=="Bound"||receipt.at("Phase")=="Detached","Reconcile the pending membership operation first.");
    WireContainerId(receipt.at("ContainerId"));
    Require(receipt.at("ContainerId")==observation.at("Id"),"Native Basic.Id changed from the provider-observed mapping.");
    NativeBinding result;result.Verified=true;result.ContainerId=receipt.at("ContainerId").get<std::string>();
    result.NamespaceId=Identity(receipt.at("NamespaceId"));result.Reason.clear();return result;
}
inline NativeBinding BindingFromLedgerRow(Json const& row,Json const& item,Json const& observation,std::string const& caller)
{
    Require(row.at("Phase")=="Bound"||row.at("Phase")=="Detached","Reconcile the pending membership intent before another native submission.");
    Require(row.at("Id")==item.at("Id")&&row.at("Epoch")==item.at("Epoch")&&row.at("KernelId")==item.at("KernelId")&&row.at("RuntimeId")==item.at("RuntimeId")&&row.at("OwnerSid")==caller&&row.at("HcsNamespaceId")==HcsContainerScopes::Read(item.at("Configuration")),"Ledger identity does not match this scoped runtime.");
    Require(row.at("Receipt").at("NamespaceId")==row.at("NamespaceId")&&row.at("Receipt").at("ContainerId")==row.at("ContainerId"),"Ledger and provider receipt disagree.");
    return BindingFromReceipt(row.at("Receipt"),item,observation,caller);
}
inline Json PendingMembership(Json row,bool add)
{
    Require(row.at("Phase")=="Bound"||row.at("Phase")=="Detached","A pending native membership operation cannot be replayed.");
    row["Phase"]=add?"PendingAdd":"PendingRemove";return row;
}
inline void RequireMembershipReconciliation(Json const& row)
{
    Require(row.at("Phase")=="Bound"||row.at("Phase")=="Detached"||row.at("Phase")=="AppliedAdd"||row.at("Phase")=="AppliedRemove",
        "A native membership submission without a durable S_OK terminal result cannot be settled from a single observation; preserve its pending intent.");
}
inline void RequireRetirement(Json const& row,Json const& item,bool nativeAbsent,Json const& namespaceProperties)
{
    Require(nativeAbsent,"Native scoped absence must be proved before retiring a container mapping.");
    Require(row.at("Id")==item.at("Id")&&row.at("Epoch")==item.at("Epoch")&&row.at("KernelId")==item.at("KernelId")&&row.at("OwnerSid")==item.at("OwnerSid")&&row.at("HcsNamespaceId")==HcsContainerScopes::Read(item.at("Configuration")),"Retirement selection belongs to another scoped incarnation.");
    Require((row.at("Phase")=="Bound"||row.at("Phase")=="Detached")&&row.at("RuntimeId")!=""&&row.at("RuntimeId")==item.at("RuntimeId"),"Uncertain native creation or modification retains its dependency.");
    Require(HcnNetworkOwnership::GuidKey(namespaceProperties.at("ID").get<std::string>())==row.at("NamespaceId").get<std::string>(),"Namespace retirement identity changed.");
    Require(!Members(namespaceProperties).count(row.at("ContainerId").get<std::string>()),"Native container membership remains; preserve its runtime mapping.");
}
inline void RequireNamespaceRetirement(std::string const& namespaceId,Json const& properties,Json const& retainedMappings,Json const& containers)
{
    Require(HcnNetworkOwnership::GuidKey(properties.at("ID").get<std::string>())==namespaceId,"Namespace retirement identity mismatch.");
    auto resources=properties.value("Resources",Json::array());
    Require(resources.is_array()&&resources.empty(),"Remove all native namespace resources before deletion.");
    Require(retainedMappings.is_array()&&containers.is_array(),"Namespace dependency inventory is unavailable.");
    for(auto const& row:retainedMappings)
        Require(row.at("NamespaceId")!=namespaceId,"A retained container mapping or pending intent depends on this namespace.");
    for(auto const& item:containers)
    {
        if(item.at("Phase")=="Deleted")continue;
        auto const& configuration=item.at("Configuration");
        if(!configuration.contains("Options"))continue;
        auto const& networking=configuration.at("Options").at("Networking");
        if(!networking.is_null())Require(networking.at("NamespaceId")!=namespaceId,"A registered owned container is configured to use this namespace.");
    }
}
inline Json Build(Json const& request,Json const& currentNamespace,Json const& currentContainer,
    Json const& observation,std::string const& caller,std::uint64_t revision,bool namespaceOwned,
    NativeBinding const& binding)
{
    Fields(request,{"Action","NamespaceId","ExpectedNamespaceProperties","ExpectedCatalogRevision","Selection"});
    auto action=request.at("Action").get<std::string>();Require(action=="HcnNamespaceContainerAdd"||action=="HcnNamespaceContainerRemove","Only Add/Remove container membership is supported.");
    auto id=Identity(request.at("NamespaceId"));
    Require(namespaceOwned,"Select a resource-manager-owned HCN namespace.");
    Require(HcnNetworkOwnership::GuidKey(currentNamespace.at("ID").get<std::string>())==id,"Namespace identity changed.");
    Require(currentNamespace.at("Type")=="Host","Only managed host HCN namespaces are supported; guest/default namespaces require their own lifecycle adapter.");
    Require(currentNamespace==request.at("ExpectedNamespaceProperties"),"Namespace changed after inspection; inspect again.");
    auto expected=request.at("ExpectedCatalogRevision");Require(expected.is_number_integer()&&expected>=0&&expected==revision,"Container catalogue revision changed; refresh inventory.");
    VerifyOwned(request.at("Selection"),currentContainer,observation,caller);
    Require(binding.Verified,binding.Reason.c_str());
    Require(binding.NamespaceId==id,"The provider-observed mapping belongs to another HCN namespace.");WireContainerId(binding.ContainerId);
    auto members=Members(currentNamespace);bool add=action=="HcnNamespaceContainerAdd";
    Require(add?!members.count(binding.ContainerId):members.count(binding.ContainerId)!=0,"Container membership no longer matches the requested operation.");
    return {{"ResourceType","Container"},{"RequestType",add?"Add":"Remove"},{"Settings",{{"ContainerId",binding.ContainerId}}}};
}
// Pure effects seam: inspect again just before apply; never replay after apply.
// Production's unavailable scoped binding fails before native modification.
template<class QueryNamespace,class ObserveContainer,class ApplyNamespace>
Json Execute(Json const& request,Json const& currentContainer,std::string const& caller,
    std::uint64_t revision,bool namespaceOwned,NativeBinding const& binding,
    QueryNamespace query,ObserveContainer observe,ApplyNamespace apply)
{
    auto before=query();auto native=observe();auto payload=Build(request,before,currentContainer,native,caller,revision,namespaceOwned,binding);
    apply(payload);Json result={{"Version",1},{"Success",true},{"Applied",true},{"ReadbackSucceeded",false},{"MembershipVerified",false}};
    try
    {
        auto after=query();result["Properties"]=after;result["ReadbackSucceeded"]=true;
        auto membership=Members(after);bool add=request.at("Action")=="HcnNamespaceContainerAdd";
        result["MembershipVerified"]=add?membership.count(binding.ContainerId)!=0:membership.count(binding.ContainerId)==0;
        if(!result.at("MembershipVerified").get<bool>())result["ReadbackError"]="Native modify succeeded but membership readback did not match; inspect before retrying.";
        auto finalNative=observe();VerifyOwned(request.at("Selection"),currentContainer,finalNative,caller);
        result["RuntimeVerified"]=true;
    }
    catch(std::exception const& error){result["ReadbackError"]=error.what();}
    catch(...){result["ReadbackError"]="Native modify succeeded but readback failed; inspect before retrying.";}
    return result;
}
}
