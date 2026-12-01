// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <rpc.h>
#include <rpcasync.h>
#include <array>
#include <atomic>
#include <memory>
#include <new>

namespace NanaBox::GuestFilesystemAsyncRpc
{
    // A broken RPC runtime must not turn repeated browse attempts into unlimited
    // retained calls. Reserve a slot before issuing any asynchronous operation.
    inline constexpr unsigned MaximumOutstandingCalls = 64;
    inline std::atomic<unsigned> OutstandingCalls{0};

    struct WindowsOperations
    {
        static PTP_TIMER CreateTimer(PTP_TIMER_CALLBACK callback, void* context, PTP_CALLBACK_ENVIRON environment) noexcept
        { return ::CreateThreadpoolTimer(callback, context, environment); }
        static void CloseTimer(PTP_TIMER timer) noexcept { ::CloseThreadpoolTimer(timer); }
        static DWORD Wait(HANDLE event, DWORD budget) noexcept { return ::WaitForSingleObject(event, budget); }
        static RPC_STATUS Cancel(RPC_ASYNC_STATE* state) noexcept { return ::RpcAsyncCancelCall(state, TRUE); }
        static RPC_STATUS Status(RPC_ASYNC_STATE* state) noexcept { return ::RpcAsyncGetCallStatus(state); }
        static RPC_STATUS Complete(RPC_ASYNC_STATE* state, RPC_STATUS* reply) noexcept { return ::RpcAsyncCompleteCall(state, reply); }
        static void Arm(PTP_TIMER timer) noexcept
        {
            // One-shot only: there can be no queued periodic callbacks holding
            // a raw context pointer when the final callback destroys it.
            ULARGE_INTEGER due{}; due.QuadPart = static_cast<ULONGLONG>(-1000000LL);
            FILETIME time{due.LowPart, due.HighPart};
            ::SetThreadpoolTimer(timer, &time, 0, 0);
        }
    };

    struct NoParameters {};

    template<class InputType, class OutputType, class Operations = WindowsOperations>
    class Call
    {
        HANDLE Event = nullptr;
        PTP_TIMER Timer = nullptr;
        HMODULE Module = nullptr;
        std::array<BYTE, SECURITY_MAX_SID_SIZE> ServerSid{};
        Call() noexcept = default;

        static void CALLBACK Reap(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept
        {
            auto call = static_cast<Call*>(context);
            if (Operations::Status(&call->State) != RPC_S_ASYNC_CALL_PENDING)
            {
                RPC_STATUS reply = RPC_S_OK;
                if (Operations::Complete(&call->State, &reply) != RPC_S_ASYNC_CALL_PENDING)
                {
                    // CloseThreadpoolTimer never waits for this callback. Its
                    // callback environment keeps the DLL loaded until all
                    // callbacks (including a rearming predecessor) return.
                    delete call;
                    return;
                }
            }
            Operations::Arm(call->Timer);
            // Ownership has passed to the next one-shot callback. Do not touch
            // the context again, even if this callback is descheduled here.
        }

        static void Retain(std::unique_ptr<Call>& owner) noexcept
        {
            auto call = owner.release();
            (void)Operations::Cancel(&call->State);
            // Cancellation errors do not establish completion. Preserve every
            // NDR buffer and the binding until Complete returns a final status.
            Operations::Arm(call->Timer);
        }

    public:
        RPC_ASYNC_STATE State{};
        RPC_BINDING_HANDLE Binding = nullptr;
        InputType Input{};
        OutputType Output{};
        Call(Call const&) = delete;
        Call& operator=(Call const&) = delete;
        ~Call()
        {
            if (Timer) Operations::CloseTimer(Timer);
            if (Binding) ::RpcBindingFree(&Binding);
            if (Event) ::CloseHandle(Event);
            if (Module) ::FreeLibrary(Module);
            OutstandingCalls.fetch_sub(1, std::memory_order_relaxed);
        }

        static RPC_STATUS Create(RPC_BINDING_HANDLE binding, PSID sid, std::unique_ptr<Call>& owner) noexcept
        {
            auto count = OutstandingCalls.load(std::memory_order_relaxed);
            do
            {
                if (count >= MaximumOutstandingCalls) return RPC_S_OUT_OF_RESOURCES;
            } while (!OutstandingCalls.compare_exchange_weak(count, count + 1, std::memory_order_relaxed));
            std::unique_ptr<Call> call(new (std::nothrow) Call);
            if (!call)
            {
                OutstandingCalls.fetch_sub(1, std::memory_order_relaxed);
                return RPC_S_OUT_OF_MEMORY;
            }
            auto result = ::RpcAsyncInitializeHandle(&call->State, sizeof(call->State));
            if (result != RPC_S_OK) return result;
            call->Event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!call->Event) return ::GetLastError();
            call->State.NotificationType = RpcNotificationTypeEvent;
            call->State.u.hEvent = call->Event;
            if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&Reap), &call->Module)) return ::GetLastError();
            TP_CALLBACK_ENVIRON environment;
            ::InitializeThreadpoolEnvironment(&environment);
            ::SetThreadpoolCallbackLibrary(&environment, call->Module);
            call->Timer = Operations::CreateTimer(&Reap, call.get(), &environment);
            auto timerError = call->Timer ? ERROR_SUCCESS : ::GetLastError();
            ::DestroyThreadpoolEnvironment(&environment);
            if (!call->Timer) return timerError;
            // The timer now owns this module reference. Its environment also
            // protects DLL code after the final context has been destroyed.
            call->Module = nullptr;
            if (!sid || !::IsValidSid(sid) || !::CopySid(static_cast<DWORD>(call->ServerSid.size()), call->ServerSid.data(), sid))
                return RPC_S_INVALID_ARG;
            result = ::RpcBindingCopy(binding, &call->Binding);
            if (result != RPC_S_OK) return result;
            RPC_SECURITY_QOS_V3_W security{};
            security.Version = RPC_C_SECURITY_QOS_VERSION_3;
            security.Capabilities = RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH | RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
            security.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
            security.ImpersonationType = RPC_C_IMP_LEVEL_IDENTIFY;
            security.Sid = call->ServerSid.data();
            result = ::RpcBindingSetAuthInfoExW(call->Binding, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
                RPC_C_AUTHN_WINNT, nullptr, RPC_C_AUTHZ_NONE, reinterpret_cast<RPC_SECURITY_QOS*>(&security));
            if (result != RPC_S_OK) return result;
            owner = std::move(call);
            return RPC_S_OK;
        }

        // Only call after the initiating stub has returned. A synchronous stub
        // error means no call was issued and may be destroyed immediately.
        static RPC_STATUS Finish(std::unique_ptr<Call>& owner, RPC_STATUS started, DWORD budget) noexcept
        {
            if (started != RPC_S_OK) return started;
            auto wait = Operations::Wait(owner->Event, budget);
            if (wait != WAIT_OBJECT_0)
            {
                Retain(owner);
                return RPC_S_CALL_CANCELLED;
            }
            RPC_STATUS reply = RPC_S_OK;
            auto result = Operations::Complete(&owner->State, &reply);
            if (result == RPC_S_ASYNC_CALL_PENDING)
            {
                Retain(owner);
                return RPC_S_CALL_CANCELLED;
            }
            return result == RPC_S_OK ? reply : result;
        }
    };
}
