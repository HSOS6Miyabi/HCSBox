// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerScope.h"
#include "HcnNamespaceContainerSettings.h"
#include "HcsLayerStore.h"
#include "HcnDiagnostics.h"
#include <Windows.h>
#include <winrt/base.h>
#include <algorithm>
#include <string_view>

namespace NanaBox::HcnNamespaceContainers
{
class NamespaceApi
{
    HMODULE Module=nullptr;
    using OpenFn=HRESULT(WINAPI*)(REFGUID,void**,PWSTR*);
    using CloseFn=HRESULT(WINAPI*)(void*);
    using QueryFn=HRESULT(WINAPI*)(void*,PCWSTR,PWSTR*,PWSTR*);
    using ModifyFn=HRESULT(WINAPI*)(void*,PCWSTR,PWSTR*);
    using EnumerateFn=HRESULT(WINAPI*)(PCWSTR,PWSTR*,PWSTR*);
    template<class T>T Import(char const* name)const
    {auto value=::GetProcAddress(Module,name);if(!value)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));return reinterpret_cast<T>(value);}
    struct Handle {void* Value=nullptr;CloseFn Close=nullptr;~Handle(){if(Value)Close(Value);}};
public:
    NamespaceApi()
    {Module=::LoadLibraryExW(L"computenetwork.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!Module)winrt::throw_last_error();}
    ~NamespaceApi(){if(Module)::FreeLibrary(Module);}
    NamespaceApi(NamespaceApi const&)=delete;
    static bool Owned(std::string const& id)
    {
        auto canonical=Identity(id);auto name=winrt::to_hstring("{"+canonical+"}");wchar_t value[32]{};DWORD bytes=sizeof(value);
        auto status=::RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\NanaBox\\ManagedHcnResources",name.c_str(),
            RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,value,&bytes);
        if(status==ERROR_FILE_NOT_FOUND||status==ERROR_PATH_NOT_FOUND)return false;winrt::check_win32(status);
        return std::wstring_view(value)==L"Namespace";
    }
    Json Query(std::string const& id)const
    {
        auto guid=winrt::guid(winrt::to_hstring(Identity(id)));Handle handle{nullptr,Import<CloseFn>("HcnCloseNamespace")};HcnDiagnostics::ObservationString error,result;
        winrt::check_hresult(Import<OpenFn>("HcnOpenNamespace")(guid,&handle.Value,error.put()));error.close();
        winrt::check_hresult(Import<QueryFn>("HcnQueryNamespaceProperties")(handle.Value,nullptr,result.put(),error.put()));
        if(!result)throw winrt::hresult_error(E_UNEXPECTED);
        Require(::wcsnlen_s(result.get(),1024*1024+1)<=1024*1024,"Namespace properties exceed the observation bound.");
        auto value=Json::parse(winrt::to_string(result.get()));
        Require(HcnNetworkOwnership::GuidKey(value.at("ID").get<std::string>())==id,"Namespace identity mismatch.");return value;
    }
    Json Inventory()const
    {
        HcnDiagnostics::ObservationString result,error;
        winrt::check_hresult(Import<EnumerateFn>("HcnEnumerateNamespaces")(nullptr,result.put(),error.put()));
        if(!result)throw winrt::hresult_error(E_UNEXPECTED);auto ids=Json::parse(winrt::to_string(result.get()));
        Require(ids.is_array()&&ids.size()<=4096,"Invalid namespace inventory.");Json rows=Json::array();
        for(auto const& id:ids)
        {
            auto key=HcnNetworkOwnership::GuidKey(id.get<std::string>());Require(!key.empty(),"Invalid namespace identity.");
            if(!Owned(key))continue;auto properties=Query(key);
            if(properties.at("Type")=="Host")rows.push_back({{"Id",key},{"Properties",properties}});
        }
        return rows;
    }
    void Apply(std::string const& id,Json const& payload)const
    {
        Require(Owned(id),"Namespace ownership was removed.");
        auto guid=winrt::guid(winrt::to_hstring(Identity(id)));Handle handle{nullptr,Import<CloseFn>("HcnCloseNamespace")};HcnDiagnostics::ObservationString error;
        winrt::check_hresult(Import<OpenFn>("HcnOpenNamespace")(guid,&handle.Value,error.put()));error.close();
        winrt::check_hresult(Import<ModifyFn>("HcnModifyNamespace")(handle.Value,winrt::to_hstring(payload.dump()).c_str(),error.put()));
    }
};
// Protected metadata shares the exclusive HCS layer/container/CCG store lock.
// Native creation intent is durable before submission; unknown outcome retains it.
class MembershipStore
{
    HcsLayers::Store& Store;
    Json Value;
    std::filesystem::path Path()const{return Store.RootPath()/L"hcn-container-memberships.json";}
public:
    explicit MembershipStore(HcsLayers::Store& store):Store(store),Value{{"Version",1},{"Revision",0},{"Records",Json::array()}}
    {
        if(!store.Exists())return;
        auto attributes=::GetFileAttributesW(Path().c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return;winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        Value=Json::parse(RuntimeStorage::ReadProtectedText(Path(),4*1024*1024));Validate();
    }
    void Validate()const
    {
        Require(Value.dump().size()<=4*1024*1024,"Membership ledger exceeds its protected metadata bound.");
        Fields(Value,{"Version","Revision","Records"});Require(Value.at("Version")==1,"Unsupported membership ledger.");
        (void)HcsLayers::Unsigned(Value.at("Revision"));Require(Value.at("Records").is_array()&&Value.at("Records").size()<=4096,"Invalid membership ledger.");
        std::set<std::string> unique;
        for(auto const& row:Value.at("Records"))
        {
            Fields(row,{"Id","OwnerSid","Epoch","KernelId","HcsNamespaceId","RuntimeId","NamespaceId","ContainerId","Phase","Before","Receipt"});
            Require(unique.emplace(Identity(row.at("Id"))).second,"Duplicate membership owner.");
            for(auto key:{"Epoch","KernelId","NamespaceId"})(void)Identity(row.at(key));
            if(row.at("HcsNamespaceId")!="")(void)Identity(row.at("HcsNamespaceId"));
            if(row.at("RuntimeId")!="")(void)Identity(row.at("RuntimeId"));
            if(row.at("ContainerId")!="")WireContainerId(row.at("ContainerId"));
            auto phase=row.at("Phase").get<std::string>();Require(phase=="Intent"||phase=="Bound"||phase=="Detached"||phase=="PendingAdd"||phase=="PendingRemove"||phase=="AppliedAdd"||phase=="AppliedRemove"||phase=="Uncertain","Invalid retained membership phase.");
            Require(row.at("OwnerSid").is_string()&&row.at("Before").is_object()&&(row.at("Receipt").is_null()||row.at("Receipt").is_object()),"Invalid membership witness.");
        }
    }
    Json const& Snapshot()const{return Value;}
    std::uint64_t Revision()const{return HcsLayers::Unsigned(Value.at("Revision"));}
    void RequireRevision(Json const& expected)const
    {Require(HcsLayers::Unsigned(expected)==Revision(),"Membership ledger changed; refresh inventory.");}
    Json* Find(std::string const& id)
    {for(auto& row:Value["Records"])if(row.at("Id")==id)return &row;return nullptr;}
    void Publish()
    {
        Require(Revision()<UINT64_MAX,"Membership ledger revision exhausted.");Value["Revision"]=Revision()+1;Validate();Store.WriteMetadata(Path(),Value);
        if(Json::parse(RuntimeStorage::ReadProtectedText(Path(),4*1024*1024))!=Value)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    std::vector<std::string> ProviderContainerIds(Json const& item)const
    {
        for(auto const& row:Value.at("Records"))if(row.at("Id")==item.at("Id"))
        {
            if(row.at("Phase")!="Bound"&&row.at("Phase")!="Detached")return {};
            auto const& receipt=row.at("Receipt");
            Require(receipt.is_object()&&receipt.at("Mapping")=="HcsNetworkingNamespaceCreationReadback"&&
                receipt.at("Selection")==Selection(item)&&receipt.at("OwnerSid")==item.at("OwnerSid")&&
                row.at("RuntimeId")==item.at("RuntimeId")&&row.at("Epoch")==item.at("Epoch")&&
                row.at("KernelId")==item.at("KernelId")&&row.at("HcsNamespaceId")==HcsContainerScopes::Read(item.at("Configuration"))&&
                receipt.at("ContainerId")==row.at("ContainerId")&&receipt.at("NamespaceId")==row.at("NamespaceId"),
                "The retained provider mapping does not belong to this scoped runtime.");
            WireContainerId(row.at("ContainerId"));return {row.at("ContainerId").get<std::string>()};
        }
        return {};
    }
    void BeforeSubmit(Json const& item)const
    {
        for(auto const& row:Value.at("Records"))if(row.at("Id")==item.at("Id"))
        {
            Require(row.at("Phase")=="Intent"&&row.at("Epoch")==item.at("Epoch")&&row.at("KernelId")==item.at("KernelId"),"Namespace creation intent changed before submission.");
            NamespaceApi api;auto id=row.at("NamespaceId").get<std::string>();
            Require(NamespaceApi::Owned(id)&&api.Query(id)==row.at("Before"),"Namespace changed after creation preparation; preserve the intent and inspect.");
        }
    }
    void BeforeCreate(Json const& item,std::string const& namespaceId)
    {
        if(namespaceId.empty())return;
        Require(!Find(item.at("Id").get<std::string>()),"A retained namespace mapping must be retired before re-creation.");
        Require(Value.at("Records").size()<4096,"Membership ledger is full.");
        NamespaceApi api;Require(NamespaceApi::Owned(namespaceId),"Select a resource-manager-owned HCN namespace.");auto before=api.Query(namespaceId);
        Require(before.at("Type")=="Host","Only managed host HCN namespaces support process-isolated container creation.");
        Require(!Members(before).count(item.at("KernelId").get<std::string>()),"A native membership already uses the fresh kernel ID.");
        Value["Records"].push_back({{"Id",item.at("Id")},{"OwnerSid",item.at("OwnerSid")},{"Epoch",item.at("Epoch")},
            {"KernelId",item.at("KernelId")},{"HcsNamespaceId",HcsContainerScopes::Read(item.at("Configuration"))},{"RuntimeId",""},
            {"NamespaceId",namespaceId},{"ContainerId",""},{"Phase","Intent"},{"Before",before},{"Receipt",nullptr}});Publish();
    }
    void CompleteCreation(Json const& item,Json const& observation)
    {
        auto* row=Find(item.at("Id").get<std::string>());if(!row)return;
        Require(row->at("Phase")=="Intent"&&row->at("Epoch")==item.at("Epoch")&&row->at("KernelId")==item.at("KernelId")&&row->at("OwnerSid")==item.at("OwnerSid"),"Creation mapping intent changed.");
        NamespaceApi api;auto namespaceId=row->at("NamespaceId").get<std::string>();Require(NamespaceApi::Owned(namespaceId),"Namespace ownership changed during creation.");
        auto witness=item;witness["Phase"]=observation.at("State");witness["RuntimeId"]=observation.at("RuntimeId");
        auto receipt=CreationReceipt(witness,observation,row->at("Before"),api.Query(namespaceId),namespaceId);
        (*row)["RuntimeId"]=observation.at("RuntimeId");(*row)["ContainerId"]=receipt.at("ContainerId");(*row)["Receipt"]=receipt;(*row)["Phase"]="Bound";Publish();
    }
    void SetPending(Json& row,bool add)
    {row=PendingMembership(row,add);Publish();}
    void CancelUnsubmitted(Json& row,std::string const& prior)
    {
        Require((row.at("Phase")=="PendingAdd"||row.at("Phase")=="PendingRemove")&&(prior=="Bound"||prior=="Detached"),"Unsubmitted membership intent changed.");
        row["Phase"]=prior;Publish();
    }
    void NativeApplied(Json& row,bool add)
    {
        Require(row.at("Phase")== (add?"PendingAdd":"PendingRemove"),"Native membership intent changed.");
        row["Phase"]=add?"AppliedAdd":"AppliedRemove";Publish();
    }
    void Reconcile(Json& row,Json const& item,Json const& observation)
    {
        Require(row.at("Epoch")==item.at("Epoch")&&row.at("OwnerSid")==item.at("OwnerSid"),"Membership incarnation changed.");
        if(row.at("Phase")=="Intent"){CompleteCreation(item,observation);return;}
        RequireMembershipReconciliation(row);
        VerifyOwned(Selection(item),item,observation,item.at("OwnerSid").get<std::string>());
        Require(row.at("Receipt").at("Selection")==Selection(item)&&row.at("ContainerId")==observation.at("Id"),"Retained native mapping changed.");
        NamespaceApi api;auto namespaceId=row.at("NamespaceId").get<std::string>();Require(NamespaceApi::Owned(namespaceId),"Namespace ownership changed.");
        bool present=Members(api.Query(namespaceId)).count(row.at("ContainerId").get<std::string>())!=0;
        row["Phase"]=present?"Bound":"Detached";row["Receipt"]["Phase"]=row.at("Phase");Publish();
    }
    // Call only after exact scoped native absence proof. Intent/unknown outcomes
    // cannot be retired just because one enumeration happened to be empty.
    void RetireExited(Json const& item)
    {
        auto* row=Find(item.at("Id").get<std::string>());if(!row)return;
        NamespaceApi api;RequireRetirement(*row,item,true,api.Query(row->at("NamespaceId").get<std::string>()));
        auto id=item.at("Id");auto& rows=Value["Records"];rows.erase(std::remove_if(rows.begin(),rows.end(),[&](Json const& value){return value.at("Id")==id;}),rows.end());Publish();
    }
    bool DependsOn(std::string const& namespaceId)const
    {for(auto const& row:Value.at("Records"))if(row.at("NamespaceId")==namespaceId)return true;return false;}
};
}
