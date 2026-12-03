// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerEndpointLeases.h"
#include "HcsLayerStore.h"
#include "HcsNamespaceApi.h"
#include "ProtectedMachineMutex.h"
#include <computenetwork.h>
#include <sddl.h>

namespace NanaBox::ContainerOptions
{
inline EndpointCatalog ReadEndpointLeaseStore(HcsLayers::Store& store)
{
    if(!store.Exists())return {};
    auto path=store.RootPath()/L"container-network-leases.json";
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {if(::GetLastError()==ERROR_FILE_NOT_FOUND)return {};winrt::throw_last_error();}
    auto result=ParseEndpointCatalog(Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024)));
    for(auto const& row:result.Leases){PSID sid=nullptr;winrt::check_bool(::ConvertStringSidToSidW(winrt::to_hstring(row.OwnerSid).c_str(),&sid));::LocalFree(sid);}
    return result;
}
class NativeEndpointEffects final:public EndpointEffects
{
    HcsLayers::Store& Store;
    struct Module {HMODULE Value=nullptr;~Module(){if(Value)::FreeLibrary(Value);}} Hcn;
    struct Text {PWSTR Value=nullptr;~Text(){::CoTaskMemFree(Value);}};
    std::string Registry(std::string const& id)
    {
        auto name=std::wstring(winrt::to_hstring(winrt::guid(id)));DWORD size=0;
        auto result=::RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\NanaBox\\ManagedHcnResources",name.c_str(),RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,nullptr,&size);
        if(result==ERROR_FILE_NOT_FOUND||result==ERROR_PATH_NOT_FOUND)return {};
        winrt::check_win32(result);Require(size&&size<=65536&&size%sizeof(wchar_t)==0,"Invalid managed HCN registry record");
        std::vector<wchar_t> text(size/sizeof(wchar_t)+1,0);
        winrt::check_win32(::RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\NanaBox\\ManagedHcnResources",name.c_str(),RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,nullptr,text.data(),&size));
        return winrt::to_string(text.data());
    }
    Json Query(char const* kind,std::string const& id)
    {
        using Open=HRESULT(WINAPI*)(REFGUID,void**,PWSTR*);using Close=HRESULT(WINAPI*)(void*);using Read=HRESULT(WINAPI*)(void*,PCWSTR,PWSTR*,PWSTR*);
        auto import=[&](std::string const& name){auto fn=::GetProcAddress(Hcn.Value,name.c_str());if(!fn)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));return fn;};
        auto open=reinterpret_cast<Open>(import(std::string("HcnOpen")+kind));auto close=reinterpret_cast<Close>(import(std::string("HcnClose")+kind));
        auto read=reinterpret_cast<Read>(import(std::string("HcnQuery")+kind+"Properties"));
        struct Handle {void* Value=nullptr;Close Release=nullptr;~Handle(){if(Value)Release(Value);}} handle{nullptr,close};Text openError,readError,properties;
        winrt::check_hresult(open(winrt::guid(Guid(id)),&handle.Value,&openError.Value));
        winrt::check_hresult(read(handle.Value,nullptr,&properties.Value,&readError.Value));Require(properties.Value!=nullptr,"HCN properties unavailable");
        auto value=Json::parse(winrt::to_string(properties.Value),nullptr,false);Require(!value.is_discarded(),"HCN properties invalid");return value;
    }
public:
    explicit NativeEndpointEffects(HcsLayers::Store& store):Store(store)
    {Hcn.Value=::LoadLibraryExW(L"computenetwork.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!Hcn.Value)winrt::throw_last_error();}
    EndpointCatalog ReadLocked()override
    {
        return ReadEndpointLeaseStore(Store);
    }
    void SaveLocked(EndpointCatalog const& value)override
    {
        auto data=Describe(value);(void)ParseEndpointCatalog(data);Store.WriteMetadata(Store.RootPath()/L"container-network-leases.json",data);
        if(Describe(ReadLocked())!=data)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    bool Registered(std::string const& kind,std::string const& id)override{return Registry(Guid(id))==kind;}
    Json QueryNamespace(std::string const& id)override{return Query("Namespace",id);}
    Json QueryEndpoint(std::string const& id)override{return Query("Endpoint",id);}
    bool NetworkOwned(std::string const& id)override
    {
        auto record=Json::parse(Registry(Guid(id)),nullptr,false);
        return !record.is_discarded()&&HcnNetworkOwnership::Matches(record,id,Query("Network",id));
    }
    std::vector<std::string> Enumerate(char const* kind)
    {
        using List=HRESULT(WINAPI*)(PCWSTR,PWSTR*,PWSTR*);
        auto fn=reinterpret_cast<List>(::GetProcAddress(Hcn.Value,(std::string("HcnEnumerate")+kind).c_str()));
        if(!fn)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));Text values,error;
        winrt::check_hresult(fn(nullptr,&values.Value,&error.Value));Require(values.Value!=nullptr,"HCN inventory unavailable");
        auto array=Json::parse(winrt::to_string(values.Value));Require(array.is_array()&&array.size()<=65536,"HCN inventory too large");
        std::vector<std::string> ids;for(auto const& value:array)ids.push_back(Guid(value));return ids;
    }
};
inline Support NativeSupport()
{
    Support result;using Version=LONG(WINAPI*)(OSVERSIONINFOW*);
    auto queryVersion=reinterpret_cast<Version>(::GetProcAddress(::GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion"));OSVERSIONINFOW version{};version.dwOSVersionInfoSize=sizeof(version);
    if(queryVersion&&queryVersion(&version)>=0)result.Build=version.dwBuildNumber;
    result.LogicalProcessors=::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    result.ScopedApi=HcsNamespaceApi::Instance().Capabilities().value("ScopedWorkflowExportsPresent",false);
    struct Module {HMODULE Value=nullptr;~Module(){if(Value)::FreeLibrary(Value);}} module{::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)};
    if(!module.Value)return result;
    auto query=reinterpret_cast<decltype(&::HcsGetServiceProperties)>(::GetProcAddress(module.Value,"HcsGetServiceProperties"));if(!query)return result;
    struct Text {PWSTR Value=nullptr;~Text(){::LocalFree(Value);}} response;
    auto hr=query(L"{\"PropertyTypes\":[\"Basic\"]}",&response.Value);if(FAILED(hr)||!response.Value)return result;
    auto value=Json::parse(winrt::to_string(response.Value),nullptr,false);if(value.is_discarded())return result;
    try
    {
        auto const& properties=value.at("Properties");Require(properties.is_array()&&properties.size()==1,"Invalid basic properties");
        auto const& versions=properties.at(0).at("SupportedSchemaVersions");Require(versions.is_array()&&versions.size()<=32,"Invalid schema versions");
        for(auto const& v:versions)if(Unsigned(v.at("Major"),UINT32_MAX)==2)
        {auto minor=Unsigned(v.at("Minor"),UINT32_MAX);result.Schema21=result.Schema21||minor>=1;result.Schema22Verified=result.Schema22Verified||minor>=2;result.Schema23Verified=result.Schema23Verified||minor>=3;}
        // This is syntax evidence only. Present-device/driver identity and
        // explicit owner selection are checked by ContainerDevices::Prepared;
        // actual HCS Create terminal success proves native acceptance.
        result.BasicQueryVerified=true;
    }
    catch(...){result.BasicQueryVerified=false;result.Schema21=false;result.Schema22Verified=false;result.Schema23Verified=false;}
    return result;
}
// Hold the global host-network lock before the container/layer catalog lock.
// The existing host resource manager holds the same global lock during mutation.
class HostMutationLeaseGuard
{
    ProtectedMachineMutex Network{L"Global\\NanaBox.HostNetwork.Mutation.v1"};
    HcsLayers::Store Store{HcsLayers::Store::OpenMode::Existing};
public:
    HcsLayers::Store& LockedStore()noexcept{return Store;}
    void Check(std::string const& kind,std::string const& id)
    {if(Store.Exists())RequireResourceUnleased(ReadEndpointLeaseStore(Store),kind,id);}
};
inline void UpdateNetworkingLease(HcsLayers::Store& store,Options const& options,std::string const& consumer,std::string const& owner,bool acquire,std::vector<std::string> const& allowedContainers={})
{
    auto catalog=ReadEndpointLeaseStore(store);std::optional<EndpointLease> next;
    if(acquire&&options.Network){NativeEndpointEffects effects(store);next=PrepareLease(effects,*options.Network,consumer,owner,allowedContainers);}
    auto existing=std::find_if(catalog.Leases.begin(),catalog.Leases.end(),[&](auto const& row){return row.ConsumerId==Guid(consumer);});
    if(!next&&existing==catalog.Leases.end())return;
    ReplaceLease(catalog,consumer,owner,std::move(next));auto data=Describe(catalog);
    store.WriteMetadata(store.RootPath()/L"container-network-leases.json",data);
    if(Describe(ReadEndpointLeaseStore(store))!=data)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}
inline void ValidateNetworkingResources(HcsLayers::Store& store,Options const& options,std::string const& consumer,std::string const& owner,bool requireLease,std::vector<std::string> const& allowedContainers={})
{
    if(!options.Configured())return;RequireSupported(options,NativeSupport());
    if(options.Network)
    {
        NativeEndpointEffects effects(store);
        if(requireLease)RequireLease(effects,*options.Network,consumer,owner,allowedContainers);
        else{auto next=PrepareLease(effects,*options.Network,consumer,owner,allowedContainers);auto preview=effects.ReadLocked();ReplaceLease(preview,consumer,owner,std::move(next));}
    }
}
}
