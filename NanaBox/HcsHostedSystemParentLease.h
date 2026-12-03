// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemModel.h"
#include "HcsNamespaceApi.h"
#include "HcsContainerCredentialGuard.h"
#include "HcsHostedSystemMutationGate.h"
#include <Mile.Helpers.h>

namespace NanaBox::HostedSystems
{
// Exact parent HCS handle and worker process stay pinned through child native
// submission/completion. Revalidation must use the authenticated owner channel.
class ParentLease
{
    ParentIdentity Identity;
    winrt::handle Process;
    std::unique_ptr<MutationGate> Mutation;
    HCS_SYSTEM System=nullptr;
    std::function<ParentIdentity()> Revalidate;
    Json Properties()const
    {
        HcsWorkflows::Operation operation;
        winrt::check_hresult(::HcsGetComputeSystemProperties(System,operation.get(),L"{}"));
        operation.MarkSubmitted();HcsWorkflows::Document result;
        auto wipe=Mile::ScopeExitTaskHandler([&](){if(result.Value)::SecureZeroMemory(result.Value,::wcslen(result.Value)*sizeof(wchar_t));});
        winrt::check_hresult(operation.Wait(10000,result));
        ContainerCCG::PrivateJson properties(result.Parse());Json identity=Json::object();
        for(auto key:{"Id","SystemType","Owner","RuntimeId","State"})
            if(properties.Value.contains(key))identity[key]=properties.Value.at(key);
        return identity;
    }
public:
    ParentLease(ParentIdentity identity,std::function<ParentIdentity()> revalidate)
        :Identity(std::move(identity)),Revalidate(std::move(revalidate))
    {
        Identity.Validate();if(!Revalidate)throw winrt::hresult_invalid_argument();
        Mutation=std::make_unique<MutationGate>(Identity.ManagedId);
        if(!Identity.NamespaceId.empty())HcsNamespaceApi::Instance().RequireScopedSupport();
        Process.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,
            Identity.Instance.at("ProcessId").get<DWORD>()));winrt::check_pointer(Process.get());
        if(RuntimeControlDetail::CreationTime(Process.get())!=Identity.Instance.at("ProcessCreationTime").get<std::uint64_t>())
            throw winrt::hresult_access_denied();
        winrt::check_hresult(HcsNamespaceApi::Instance().Open(Identity.NamespaceId,Identity.KernelId,&System));
        try{Check();}catch(...){::HcsCloseComputeSystem(System);System=nullptr;throw;}
    }
    ~ParentLease(){if(System)::HcsCloseComputeSystem(System);}
    ParentLease(ParentLease const&)=delete;ParentLease& operator=(ParentLease const&)=delete;
    ParentIdentity const& Get()const noexcept{return Identity;}
    void Check()const
    {
        if(::WaitForSingleObject(Process.get(),0)!=WAIT_TIMEOUT||!Identity.Same(Revalidate()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        VerifyParentProperties(Identity,Properties());
    }
    HCS_SYSTEM Handle()const{Check();return System;}
};
}
