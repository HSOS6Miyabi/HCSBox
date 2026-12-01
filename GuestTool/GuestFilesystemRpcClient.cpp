// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemRpcClient.h"
#include <cwchar>
#include "GuestFilesystemAsyncRpc.h"
#pragma comment(lib, "rpcrt4.lib")

namespace
{
    // Keep SEH isolated from C++ stack objects. Handle only RPC exceptions.
    __declspec(noinline) RPC_STATUS QueryCall(RPC_ASYNC_STATE* Async, RPC_BINDING_HANDLE Binding, NBGFS_STATUS* Status) noexcept
    {
        RPC_STATUS Result;
        RpcTryExcept { Result = NbgfsClient_Query(Async, Binding, Status); }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())) { Result = RpcExceptionCode(); }
        RpcEndExcept
        return Result;
    }
    __declspec(noinline) RPC_STATUS AcquireCall(RPC_ASYNC_STATE* Async, RPC_BINDING_HANDLE Binding,
        NBGFS_EXPECTED_INSTANCE const* Expected, NBGFS_SOCKET_TICKET* Ticket) noexcept
    {
        RPC_STATUS Result;
        RpcTryExcept { Result = NbgfsClient_Acquire(Async, Binding, Expected, Ticket); }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())) { Result = RpcExceptionCode(); }
        RpcEndExcept
        return Result;
    }
    __declspec(noinline) RPC_STATUS ReleaseCall(RPC_ASYNC_STATE* Async, RPC_BINDING_HANDLE Binding, GUID const* LeaseId) noexcept
    {
        RPC_STATUS Result;
        RpcTryExcept { Result = NbgfsClient_Release(Async, Binding, LeaseId); }
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())) { Result = RpcExceptionCode(); }
        RpcEndExcept
        return Result;
    }
    void Check(RPC_STATUS Result, char const* Operation)
    {
        if (Result != RPC_S_OK) throw NanaBox::GuestFilesystemRpc::Error(Operation, Result);
    }
}

namespace NanaBox::GuestFilesystemRpc
{
    Client::Client(std::wstring const& Endpoint, PSID ExpectedServerSid, unsigned long TimeoutMilliseconds) : Timeout(TimeoutMilliseconds)
    {
        if (Endpoint.empty() || Endpoint.size() > 200 || Endpoint.find_first_of(L"\\/:\r\n\0", 0, 6) != std::wstring::npos ||
            !ExpectedServerSid || !::IsValidSid(ExpectedServerSid) || !TimeoutMilliseconds || TimeoutMilliseconds > 30000)
            throw Error("Invalid local guest filesystem RPC binding", RPC_S_INVALID_ARG);
        auto SidBytes = ::GetLengthSid(ExpectedServerSid);
        if (SidBytes > ServerSid.size() || !::CopySid(static_cast<DWORD>(ServerSid.size()), ServerSid.data(), ExpectedServerSid))
            throw Error("Cannot pin the RPC server identity", RPC_S_INVALID_ARG);
        RPC_WSTR Text = nullptr;
        wchar_t Protocol[] = L"ncalrpc";
        Check(::RpcStringBindingComposeW(nullptr, reinterpret_cast<RPC_WSTR>(Protocol), nullptr,
            reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(Endpoint.c_str())), nullptr, &Text), "Cannot compose local RPC binding");
        auto Result = ::RpcBindingFromStringBindingW(Text, &Binding);
        ::RpcStringFreeW(&Text);
        Check(Result, "Cannot create local RPC binding");
        try
        {
            RPC_SECURITY_QOS_V3_W Security{};
            Security.Version = RPC_C_SECURITY_QOS_VERSION_3;
            Security.Capabilities = RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH | RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
            Security.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
            Security.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
            Security.Sid = ServerSid.data();
            Check(::RpcBindingSetAuthInfoExW(Binding, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
                RPC_C_AUTHN_WINNT, nullptr, RPC_C_AUTHZ_NONE, reinterpret_cast<RPC_SECURITY_QOS*>(&Security)),
                "Cannot authenticate local RPC server");
        }
        catch (...) { ::RpcBindingFree(&Binding); throw; }
    }
    Client::~Client() { if (Binding) ::RpcBindingFree(&Binding); }
    namespace Async = NanaBox::GuestFilesystemAsyncRpc;
    NBGFS_STATUS Client::Query() const
    {
        using Call = Async::Call<Async::NoParameters, NBGFS_STATUS>;
        std::unique_ptr<Call> call;
        Check(Call::Create(Binding, const_cast<BYTE*>(ServerSid.data()), call), "Cannot prepare guest filesystem status call");
        Check(Call::Finish(call, QueryCall(&call->State, call->Binding, &call->Output), Timeout), "Guest filesystem status failed");
        auto Result = call->Output;
        if (Result.Ready > 1 || Result.ReadOnly > 1 || Result.Alias[200] != L'\0')
            throw Error("Invalid guest filesystem status", RPC_S_INVALID_ARG);
        return Result;
    }
    NBGFS_SOCKET_TICKET Client::Acquire(NBGFS_EXPECTED_INSTANCE const& Expected) const
    {
        if (!Expected.Generation || !Expected.OwnerProcessId || !Expected.OwnerCreationTime || ::IsEqualGUID(Expected.RuntimeId, GUID{}))
            throw Error("A complete runtime instance is required", RPC_S_INVALID_ARG);
        using Call = Async::Call<NBGFS_EXPECTED_INSTANCE, NBGFS_SOCKET_TICKET>;
        std::unique_ptr<Call> call;
        Check(Call::Create(Binding, const_cast<BYTE*>(ServerSid.data()), call), "Cannot prepare guest filesystem socket acquisition");
        call->Input = Expected;
        Check(Call::Finish(call, AcquireCall(&call->State, call->Binding, &call->Input, &call->Output), Timeout), "Guest filesystem socket acquisition failed");
        auto Result = call->Output;
        if (Result.Size != SocketTransfer::TicketSize || ::IsEqualGUID(Result.LeaseId, GUID{}))
            throw Error("Invalid guest filesystem socket ticket", RPC_S_INVALID_ARG);
        return Result;
    }
    void Client::Release(GUID const& LeaseId) const
    {
        if (::IsEqualGUID(LeaseId, GUID{})) throw Error("A socket lease is required", RPC_S_INVALID_ARG);
        using Call = Async::Call<GUID, Async::NoParameters>;
        std::unique_ptr<Call> call;
        Check(Call::Create(Binding, const_cast<BYTE*>(ServerSid.data()), call), "Cannot prepare guest filesystem socket release");
        call->Input = LeaseId;
        Check(Call::Finish(call, ReleaseCall(&call->State, call->Binding, &call->Input), Timeout), "Guest filesystem socket release failed");
    }
}
