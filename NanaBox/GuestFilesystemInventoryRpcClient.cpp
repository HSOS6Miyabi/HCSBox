// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemInventoryRpcShared.h"
#include "GuestFilesystemAccessSettings.h"
#include "GuestFilesystemInventoryCollection.h"
#include <chrono>
#include <cwchar>
#include "../GuestTool/GuestFilesystemAsyncRpc.h"
#pragma comment(lib,"ole32.lib")

namespace
{
    using namespace NanaBox::GuestFilesystemInventoryRpc;
    struct ServiceHandle
    {
        SC_HANDLE Value=nullptr;
        ~ServiceHandle(){if(Value)::CloseServiceHandle(Value);}
    };
    struct BindingHandle
    {
        RPC_BINDING_HANDLE Value=nullptr;
        ~BindingHandle(){if(Value)::RpcBindingFree(&Value);}
    };
    __declspec(noinline) RPC_STATUS StartCall(PRPC_ASYNC_STATE Async,RPC_BINDING_HANDLE Binding,
        ULONG Offset,NBGFI_PAGE* Page)noexcept
    {
        RPC_STATUS Code;
        RpcTryExcept{Code=NbgfiClient_EnumerateGuests(Async,Binding,Offset,Page);}
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())){Code=RpcExceptionCode();}
        RpcEndExcept
        return Code;
    }
    SERVICE_STATUS_PROCESS Status(SC_HANDLE Service)
    {
        SERVICE_STATUS_PROCESS Result{};DWORD Bytes=0;
        winrt::check_bool(::QueryServiceStatusEx(Service,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&Result),sizeof(Result),&Bytes));
        if(Result.dwCurrentState!=SERVICE_RUNNING||!Result.dwProcessId)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE));
        return Result;
    }
    std::string GuidText(GUID const& Id)
    {
        wchar_t Text[39]{};
        if(!::StringFromGUID2(Id,Text,ARRAYSIZE(Text)))throw winrt::hresult_invalid_argument();
        return winrt::to_string(Text);
    }
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestAll(std::wstring const& ServiceName)
{
    return RequestAll(ServiceName,30000);
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestAll(std::wstring const& ServiceName,std::uint32_t BudgetMilliseconds)
{
    if(!BudgetMilliseconds||BudgetMilliseconds>30000)throw winrt::hresult_invalid_argument();
    auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(BudgetMilliseconds);
    return CollectGuestFilesystemInventory([&](std::uint32_t offset)
    {
        auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        if(remaining<=0)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return RequestPage(ServiceName,offset,static_cast<std::uint32_t>((std::min)(remaining,static_cast<decltype(remaining)>(10000))));
    },[&]()
    {
        if(std::chrono::steady_clock::now()>=deadline)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Guest file discovery exceeded its browse budget");
    });
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestPage(std::wstring const& ServiceName,std::uint32_t Offset)
{
    return RequestPage(ServiceName,Offset,10000);
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestPage(std::wstring const& ServiceName,std::uint32_t Offset,std::uint32_t BudgetMilliseconds)
{
    if(!BudgetMilliseconds||BudgetMilliseconds>10000)throw winrt::hresult_invalid_argument();
    wchar_t const* Stage=L"Validate guest file discovery service";
    try
    {
    auto Address=Endpoint(ServiceName);
    Stage=L"Open guest file discovery service";
    ServiceHandle Manager{::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT)};winrt::check_bool(Manager.Value!=nullptr);
    ServiceHandle Service{::OpenServiceW(Manager.Value,ServiceName.c_str(),SERVICE_QUERY_STATUS)};winrt::check_bool(Service.Value!=nullptr);
    auto Before=Status(Service.Value);
    // Ordinary accounts need not have handles to a LocalSystem process.
    // Authenticate SYSTEM through RPC, then correlate its kernel-produced
    // reply identity with SCM before and after the call. Do not broaden the
    // service process DACL merely to make discovery possible.
    BindingHandle Binding;RPC_WSTR Text=nullptr;
    Stage=L"Create local guest file discovery binding";
    CheckRpc(::RpcStringBindingComposeW(nullptr,reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),nullptr,
        reinterpret_cast<RPC_WSTR>(Address.data()),nullptr,&Text));
    auto Code=::RpcBindingFromStringBindingW(Text,&Binding.Value);::RpcStringFreeW(&Text);CheckRpc(Code);
    BYTE SystemSid[SECURITY_MAX_SID_SIZE]{};DWORD SidSize=sizeof(SystemSid);
    winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid,nullptr,SystemSid,&SidSize));
    RPC_SECURITY_QOS_V3_W Security{};Security.Version=RPC_C_SECURITY_QOS_VERSION_3;
    Security.Capabilities=RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH|RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
    Security.IdentityTracking=RPC_C_QOS_IDENTITY_STATIC;Security.ImpersonationType=RPC_C_IMP_LEVEL_IDENTIFY;Security.Sid=SystemSid;
    Stage=L"Authenticate guest file discovery service";
    CheckRpc(::RpcBindingSetAuthInfoExW(Binding.Value,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_AUTHN_WINNT,nullptr,
        RPC_C_AUTHZ_NONE,reinterpret_cast<RPC_SECURITY_QOS*>(&Security)));
    Stage=L"Enumerate authorized running guests";
    using Call=NanaBox::GuestFilesystemAsyncRpc::Call<ULONG,NBGFI_PAGE>;
    std::unique_ptr<Call> call;CheckRpc(Call::Create(Binding.Value,SystemSid,call));call->Input=Offset;
    CheckRpc(Call::Finish(call,StartCall(&call->State,call->Binding,call->Input,&call->Output),BudgetMilliseconds));
    auto const& Page=call->Output;
    Stage=L"Validate guest file discovery reply";
    if(Page.Version!=1||Page.Count>8||Page.Complete>1||Page.ServiceProcessId!=Before.dwProcessId||
        !Page.ServiceCreationTime||Page.Count>UINT32_MAX-Offset||Page.NextOffset!=Offset+Page.Count||
        (!Page.Complete&&Page.Count!=8))throw winrt::hresult_access_denied();
    nlohmann::json Items=nlohmann::json::array();
    constexpr GUID Parent{0xa42e7cda,0xd03f,0x480c,{0x9c,0xc2,0xa4,0xde,0x20,0xab,0xb8,0x78}};
    constexpr GUID Any{0xffffffff,0xffff,0xffff,{0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}};
    for(ULONG i=0;i<Page.Count;++i)
    {
        auto const& Entry=Page.Entries[i];
        if(::IsEqualGUID(Entry.ManagedId,GUID{})||::IsEqualGUID(Entry.RuntimeId,GUID{})||
            ::IsEqualGUID(Entry.RuntimeId,Parent)||::IsEqualGUID(Entry.RuntimeId,Any)||!Entry.Generation||
            !Entry.OwnerProcessId||!Entry.OwnerCreationTime||!Entry.ApprovalRevision||Entry.ReadOnly>1||Entry.Alias[200])
            throw winrt::hresult_access_denied();
        auto Alias=winrt::to_string(std::wstring_view(Entry.Alias,std::wcslen(Entry.Alias)));
        NanaBox::GuestFilesystemAccessConfiguration Access;Access.Alias=Alias;NanaBox::ValidateGuestFilesystemAccess(Access);
        if(Alias.empty())throw winrt::hresult_access_denied();
        Items.push_back({{"Id",GuidText(Entry.ManagedId)},{"Alias",Alias},{"ReadOnly",Entry.ReadOnly!=0},
            {"ApprovalRevision",Entry.ApprovalRevision},{"Instance",{{"RuntimeId",GuidText(Entry.RuntimeId)},
                {"Generation",Entry.Generation},{"ProcessId",Entry.OwnerProcessId},{"ProcessCreationTime",Entry.OwnerCreationTime}}}});
    }
    Stage=L"Confirm guest file discovery service instance";
    auto After=Status(Service.Value);
    if(After.dwProcessId!=Before.dwProcessId)
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_RETRY));
    return {{"Version",1},{"Success",true},{"Items",std::move(Items)},{"NextOffset",Page.NextOffset},{"Complete",Page.Complete!=0},
        {"ServiceInstance",{{"ProcessId",Page.ServiceProcessId},{"ProcessCreationTime",Page.ServiceCreationTime}}}};
    }
    catch(winrt::hresult_error const& Error){throw winrt::hresult_error(Error.code(),Stage);}
}

namespace
{
    __declspec(noinline) RPC_STATUS StartManagedShutdown(PRPC_ASYNC_STATE state, RPC_BINDING_HANDLE binding,
        NBGFI_SHUTDOWN* target, NBGFI_SHUTDOWN_REPLY* reply) noexcept
    {
        RPC_STATUS code;
        RpcTryExcept { code = NbgfiClient_ManagedShutdown(state, binding, target, reply); }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())) { code = RpcExceptionCode(); }
        RpcEndExcept
        return code;
    }

    NBGFI_SHUTDOWN CallManagedShutdown(NBGFI_SHUTDOWN const& target)
    {
        std::wstring serviceName = L"NanaBox.Runtime";
        auto address = Endpoint(serviceName);
        ServiceHandle manager{::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
        winrt::check_bool(manager.Value != nullptr);
        ServiceHandle service{::OpenServiceW(manager.Value, serviceName.c_str(), SERVICE_QUERY_STATUS)};
        winrt::check_bool(service.Value != nullptr);
        auto before = Status(service.Value);
        BindingHandle binding; RPC_WSTR text = nullptr;
        CheckRpc(::RpcStringBindingComposeW(nullptr, reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")), nullptr,
            reinterpret_cast<RPC_WSTR>(address.data()), nullptr, &text));
        auto code = ::RpcBindingFromStringBindingW(text, &binding.Value);
        ::RpcStringFreeW(&text);
        CheckRpc(code);
        BYTE systemSid[SECURITY_MAX_SID_SIZE]{}; DWORD sidSize = sizeof(systemSid);
        winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid, nullptr, systemSid, &sidSize));
        RPC_SECURITY_QOS_V3_W security{};
        security.Version = RPC_C_SECURITY_QOS_VERSION_3;
        security.Capabilities = RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH | RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
        security.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
        security.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
        security.Sid = systemSid;
        CheckRpc(::RpcBindingSetAuthInfoExW(binding.Value, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
            RPC_C_AUTHN_WINNT, nullptr, RPC_C_AUTHZ_NONE, reinterpret_cast<RPC_SECURITY_QOS*>(&security)));
        using Call = NanaBox::GuestFilesystemAsyncRpc::Call<NBGFI_SHUTDOWN, NBGFI_SHUTDOWN_REPLY>;
        std::unique_ptr<Call> call;
        CheckRpc(Call::Create(binding.Value, systemSid, call));
        call->Input = target;
        CheckRpc(Call::Finish(call, StartManagedShutdown(&call->State, call->Binding, &call->Input, &call->Output), 7000));
        auto const& reply = call->Output;
        auto const& exact = reply.Target;
        if (reply.ServiceProcessId != before.dwProcessId || !reply.ServiceCreationTime ||
            Status(service.Value).dwProcessId != before.dwProcessId || exact.Inspect != target.Inspect ||
            !::IsEqualGUID(exact.ManagedId, target.ManagedId) || ::IsEqualGUID(exact.RuntimeId, GUID{}) ||
            !exact.Generation || !exact.GrantRevision)
            throw winrt::hresult_access_denied();
        if (!target.Inspect && (!::IsEqualGUID(exact.RuntimeId, target.RuntimeId) ||
            exact.Generation != target.Generation || exact.GrantRevision != target.GrantRevision ||
            exact.Sequence != target.Sequence))
            throw winrt::hresult_access_denied();
        return exact;
    }
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::InspectManagedShutdown(std::wstring const& VmId)
{
    NBGFI_SHUTDOWN target{};
    target.ManagedId = winrt::guid(VmId);
    target.Inspect = 1;
    auto exact = CallManagedShutdown(target);
    return {{"Version", 1}, {"Verb", "Stop"}, {"VmId", GuidText(exact.ManagedId)},
        {"RuntimeId", GuidText(exact.RuntimeId)}, {"Generation", exact.Generation},
        {"GrantRevision", exact.GrantRevision}, {"ExpectedSequence", exact.Sequence}};
}

void NanaBox::GuestFilesystemInventoryRpc::SubmitManagedShutdown(nlohmann::json const& ExactTarget)
{
    NBGFI_SHUTDOWN target{};
    target.ManagedId = winrt::guid(ExactTarget.at("VmId").get<std::string>());
    target.RuntimeId = winrt::guid(ExactTarget.at("RuntimeId").get<std::string>());
    target.Generation = ExactTarget.at("Generation").get<std::uint64_t>();
    target.GrantRevision = ExactTarget.at("GrantRevision").get<std::uint64_t>();
    target.Sequence = ExactTarget.at("ExpectedSequence").get<std::uint64_t>();
    (void)CallManagedShutdown(target);
}
