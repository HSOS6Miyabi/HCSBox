// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included only by RuntimeService.cpp, after its private ownership helpers.
#pragma once
#include "HcsHostedSystemParentLease.h"
namespace
{
inline std::string HostedCallerSid()
{
    winrt::handle token;
    if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
    {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
    DWORD size=0;::GetTokenInformation(token.get(),TokenUser,nullptr,0,&size);
    if(!size||size>65536)throw winrt::hresult_access_denied();
    std::vector<BYTE> bytes(size);winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,bytes.data(),size,&size));
    PWSTR sid=nullptr;winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid,&sid));
    auto free=Mile::ScopeExitTaskHandler([&](){::LocalFree(sid);});return winrt::to_string(sid);
}
template<class Configuration> void RequireHostedRuntimeIdentity(Configuration const& config,Json const& status)
{
    // Explicit WCOW workers generate a fresh native kernel per creation. The
    // protected snapshot binds namespace/role; authenticated status binds that
    // exact runtime kernel, checked again on the opened HCS handle.
    if(status.at("Name")!=config.Name||!status.contains("HcsIdentity")||!status.contains("KernelId"))
        throw winrt::hresult_access_denied();
    if(status.value("HcsTemplateTransition",false)||status.value("HcsMigrationTransition",false))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto actual=NanaBox::HcsNamespaceIdentity::Parse(status.at("HcsIdentity"));actual.Validate();
    if(!actual.HasKernelId()||actual.NamespaceId!=config.HcsIdentity.NamespaceId||
        status.at("KernelId")!=actual.KernelName(config.Name))throw winrt::hresult_access_denied();
}
inline NanaBox::HostedSystems::ParentIdentity ResolveHostedParent(Catalog const& store,
    NanaBox::HostedSystems::Selection const& selection,Json* creatorBinding=nullptr)
{
    using namespace NanaBox;
    auto service=OpenService(store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
    Json profile;unsigned count=0;
    store.Edit([&](Json& data){for(auto const& item:data.at("Machines"))
        if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==selection.ManagedId){profile=item;++count;}},false,1000);
    if(count!=1||!profile.value("PendingAction",std::string()).empty())throw winrt::hresult_access_denied();
    auto owner=HostedCallerSid();
    if(profile.value("WcowOwnerSid",std::string())!=owner)throw winrt::hresult_access_denied();
    auto snapshot=store.Root/(winrt::to_hstring(profile.at("Id").get<std::string>()).c_str()+std::wstring(L".7b"));
    if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
    auto guard=RequireProtectedStorage(snapshot);
    auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
    if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
    if(profile.value("RuntimeRole",std::string())!="WcowUtilityVm"||!configuration.WcowUtilityVm.Configured||
        profile.at("WcowConfiguration")!=configuration.WcowUtilityVm.Describe())throw winrt::hresult_access_denied();
    if(creatorBinding)*creatorBinding={{"ManagedId",selection.ManagedId},{"OwnerSid",owner},{"CreatorRole","WcowUtilityVm"},
        {"NamespaceId",configuration.HcsIdentity.NamespaceId},{"SnapshotPath",winrt::to_string(snapshot.wstring())},
        {"Settings",configuration.WcowUtilityVm.Describe()}};
    Worker worker;
    if(!Adopt(store,profile,worker,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)||!Alive(worker))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
    auto status=Control(worker,"Status",1000);RequireHostedRuntimeIdentity(configuration,status);
    if(status.value("State",std::string())!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto instance=RuntimeInstanceFromStatus(status);RuntimeControlDetail::RequireInstance(selection.Instance,instance);
    HostedSystems::ParentIdentity parent{selection.ManagedId,owner,configuration.HcsIdentity.NamespaceId,
        status.at("KernelId"),"NanaBox.Wcow."+selection.ManagedId+"."+status.at("KernelId").get<std::string>(),instance};
    parent.Validate();
    // This proves ownership/liveness only. Guest storage admission separately
    // proves Windows inbox GCS/connection and reserved controller/LUN capacity.
    // Read-only resolver must not reacquire the caller's per-parent mutation
    // mutex through another process/thread. The caller acquires ParentLease;
    // this route proves the exact authenticated worker and opened native handle.
    HCS_SYSTEM system=nullptr;winrt::check_hresult(HcsNamespaceApi::Instance().Open(parent.NamespaceId,parent.KernelId,&system));
    auto close=Mile::ScopeExitTaskHandler([&](){if(system)::HcsCloseComputeSystem(system);});
    HcsWorkflows::Operation operation;
    winrt::check_hresult(::HcsGetComputeSystemProperties(system,operation.get(),L"{}"));operation.MarkSubmitted();
    HcsWorkflows::Document document;auto wipe=Mile::ScopeExitTaskHandler([&](){if(document.Value)::SecureZeroMemory(document.Value,::wcslen(document.Value)*sizeof(wchar_t));});
    winrt::check_hresult(operation.Wait(10000,document));ContainerCCG::PrivateJson properties(document.Parse());
    HostedSystems::VerifyParentProperties(parent,properties.Value);
    auto after=Control(worker,"Status",1000);RequireHostedRuntimeIdentity(configuration,after);
    if(after.value("State",std::string())!="Running"||after.at("KernelId")!=parent.KernelId||!Alive(worker))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    RuntimeControlDetail::RequireInstance(parent.Instance,RuntimeInstanceFromStatus(after));return parent;
}
}
