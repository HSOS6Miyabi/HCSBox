// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerManagement.h"

namespace NanaBox::HcnNamespaceContainers
{
inline std::string ConfiguredNamespace(Json const& item)
{
    auto configuration=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    return configuration.Options.Network?configuration.Options.Network->NamespaceId:std::string();
}
inline Json ExecuteOwned(Json const& input)
{
    Require(input.is_object()&&input.dump().size()<=1024*1024,"Invalid namespace container request.");
    auto action=input.at("Action").get<std::string>();auto caller=HcsContainers::CallerSid();
    HcsLayers::Store store(HcsLayers::Store::OpenMode::Existing);
    Require(store.Exists(),"Register owned containers and their prepared resources first.");
    auto catalog=HcsContainers::Catalog::Read(store);MembershipStore memberships(store);NamespaceApi namespaces;
    if(action=="HcnNamespaceContainerInventory")
    {
        Fields(input,{"Action"});auto rows=Json::array();HcsContainers::Native native;
        auto visible=catalog.Visible(caller);
        for(auto const& item:visible.at("Containers"))
        {
            if(item.at("Phase")=="Deleted")continue;
            Json row={{"Selection",Selection(item)},{"Phase",item.at("Phase")},{"ConfiguredNamespaceId",ConfiguredNamespace(item)},{"MappingAvailable",false},{"Reason","Create this container with a selected managed namespace to establish a provider-observed mapping."}};
            if(auto mapping=memberships.Find(item.at("Id").get<std::string>()))
                row["Membership"]={{"NamespaceId",mapping->at("NamespaceId")},{"Phase",mapping->at("Phase")}};
            try
            {
                auto observed=native.Observe(item,item.at("RuntimeId")!="");
                if(!observed.is_null())
                {
                    row["Observation"]=observed;
                    if(auto mapping=memberships.Find(item.at("Id").get<std::string>());mapping&&!mapping->at("Receipt").is_null()&&(mapping->at("Phase")=="Bound"||mapping->at("Phase")=="Detached"))
                    {auto binding=BindingFromLedgerRow(*mapping,item,observed,caller);row["MappingAvailable"]=binding.Verified;row["Reason"]="";}
                }
            }
            catch(...){row["Reason"]="The exact scoped native identity or retained mapping could not be verified; refresh or explicitly reconcile.";}
            rows.push_back(std::move(row));
        }
        return {{"Version",1},{"Success",true},{"CatalogRevision",catalog.Revision()},{"MembershipRevision",memberships.Revision()},
            {"Namespaces",namespaces.Inventory()},{"Containers",rows},{"MappingContract","HcsNetworkingNamespaceCreationReadback"}};
    }
    bool reconcile=action=="HcnNamespaceContainerReconcile";
    bool add=action=="HcnNamespaceContainerAdd",remove=action=="HcnNamespaceContainerRemove";
    Require(reconcile||add||remove,"Unknown namespace container action.");
    Fields(input,{"Action","NamespaceId","ExpectedNamespaceProperties","ExpectedCatalogRevision","ExpectedMembershipRevision","Selection"});
    auto selected=input.at("Selection");Fields(selected,{"Id","Epoch","KernelId","RuntimeId","HcsNamespaceId"});
    catalog.RequireRevision(HcsLayers::Unsigned(input.at("ExpectedCatalogRevision")));memberships.RequireRevision(input.at("ExpectedMembershipRevision"));
    auto& item=catalog.Find(Identity(selected.at("Id")),caller,Identity(selected.at("Epoch")));
    Require(selected==Selection(item),"Container selection is stale.");auto namespaceId=Identity(input.at("NamespaceId"));
    Require(NamespaceApi::Owned(namespaceId),"Select a managed HCN namespace.");auto before=namespaces.Query(namespaceId);
    Require(before.at("Type")=="Host"&&before==input.at("ExpectedNamespaceProperties"),"Namespace properties changed; inspect again.");
    HcsContainers::Native native;HcsContainers::Native::System held(native);
    auto observed=native.Open(item,held);
    auto* row=memberships.Find(item.at("Id").get<std::string>());
    Require(row&&row->at("NamespaceId")==namespaceId&&row->at("OwnerSid")==caller,"No owned creation receipt exists for this selected namespace.");
    if(reconcile)
    {
        memberships.Reconcile(*row,item,observed);
        return {{"Version",1},{"Success",true},{"Reconciled",true},{"MembershipRevision",memberships.Revision()}};
    }
    Require(row->at("Phase")=="Bound"||row->at("Phase")=="Detached","Reconcile the retained membership operation before another native mutation.");
    auto binding=BindingFromLedgerRow(*row,item,observed,caller);
    auto request=input;request.erase("ExpectedMembershipRevision");
    // Check all authority and optimistic baselines before publishing intent.
    auto payload=Build(request,before,item,observed,caller,catalog.Revision(),true,binding);
    auto priorPhase=row->at("Phase").get<std::string>();
    memberships.SetPending(*row,add);bool submitted=false;
    Json result={{"Version",1},{"Success",false},{"Applied",false},{"OutcomeUnknown",true},{"NativeTerminalKnown",false},{"ReadbackSucceeded",false}};
    try
    {
        // Exact HCS handle stays pinned across native HCN apply and readback.
        auto current=namespaces.Query(namespaceId);Require(current==before,"Namespace changed before native submission.");
        submitted=true;namespaces.Apply(namespaceId,payload);result["Applied"]=true;result["Success"]=true;
        memberships.NativeApplied(*row,add);result["NativeTerminalKnown"]=true; // durable S_OK proof precedes recoverable readback
        auto after=namespaces.Query(namespaceId);result["Properties"]=after;result["ReadbackSucceeded"]=true;
        bool present=Members(after).count(binding.ContainerId)!=0;result["MembershipVerified"]=add?present:!present;
        Require(result.at("MembershipVerified").get<bool>(),"Native membership readback does not match the submitted operation.");
        HcsContainers::Native::System finalHandle(native);auto finalNative=native.Open(item,finalHandle);VerifyOwned(selected,item,finalNative,caller);
        memberships.Reconcile(*row,item,finalNative);result["OutcomeUnknown"]=false;
    }
    catch(...)
    {
        // Retained Pending intent blocks retries and lifecycle retirement.
        // Do not expose native HCS diagnostic payloads (CCG may be present).
        result["Notice"]=result.at("NativeTerminalKnown").get<bool>()?
            "Native modification returned S_OK and is durably recorded; readback remains uncertain. Explicitly reconcile without repeating the mutation.":
            "Native submission or its durable terminal result could not be established. Preserve the pending intent; a single readback cannot authorize settling or repeating it.";
        if(!submitted)
        {
            // Local control flow proves HcnModifyNamespace was never entered.
            // An interruption before this publication still retains Pending.
            try
            {
                memberships.CancelUnsubmitted(*row,priorPhase);result["OutcomeUnknown"]=false;
                result["Notice"]="Namespace preflight changed before native submission; no native modification was attempted. Refresh the inspected baseline.";
            }
            catch(...){} // publication uncertainty preserves the durable intent
        }
    }
    result["MembershipRevision"]=memberships.Revision();return result;
}
inline void RequireNamespaceUnreferenced(std::string const& id,HcsLayers::Store& store)
{
    if(!store.Exists())return;
    MembershipStore memberships(store);(void)HcsContainers::Catalog::Read(store);
    auto path=store.RootPath()/L"containers.json";Json containers=Json::array();
    if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)
        containers=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024)).at("Containers");
    else if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
    NamespaceApi namespaces;RequireNamespaceRetirement(id,namespaces.Query(id),memberships.Snapshot().at("Records"),containers);
}
inline void RequireNamespaceUnreferenced(std::string const& id)
{
    HcsLayers::Store store(HcsLayers::Store::OpenMode::Existing);
    RequireNamespaceUnreferenced(id,store);
}
}
