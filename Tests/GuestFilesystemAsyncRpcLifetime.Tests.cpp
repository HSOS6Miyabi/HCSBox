// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestFilesystemAsyncRpc.h"
#include <array>
#include <atomic>
#include <iostream>
#include <memory>
#include <vector>

namespace
{
    using namespace NanaBox::GuestFilesystemAsyncRpc;
    struct Input { ULONG Value = 0; };
    struct Output
    {
        static inline std::atomic<unsigned> Destroyed{0};
        ULONG Value = 0;
        ~Output() { ++Destroyed; }
    };
    struct FakeOperations : WindowsOperations
    {
        static inline DWORD WaitResult = WAIT_TIMEOUT;
        static inline RPC_STATUS CancelResult = RPC_S_OK;
        static inline RPC_STATUS StatusResult = RPC_S_ASYNC_CALL_PENDING;
        static inline RPC_STATUS CompleteResult = RPC_S_OK;
        static inline RPC_STATUS ReplyResult = RPC_S_OK;
        static inline PTP_TIMER_CALLBACK Callback = nullptr;
        static inline void* Context = nullptr;
        static inline PTP_TIMER Timer = nullptr;
        static inline DWORD LastWaitBudget = 0;
        static inline unsigned WaitCalls = 0, CancelCalls = 0, StatusCalls = 0;
        static inline unsigned CompleteCalls = 0, ArmCalls = 0, CreateTimerCalls = 0, CloseTimerCalls = 0;

        static void Reset()
        {
            WaitResult = WAIT_TIMEOUT; CancelResult = RPC_S_OK; StatusResult = RPC_S_ASYNC_CALL_PENDING;
            CompleteResult = RPC_S_OK; ReplyResult = RPC_S_OK; Callback = nullptr; Context = nullptr; Timer = nullptr;
            LastWaitBudget = 0;
            WaitCalls = CancelCalls = StatusCalls = CompleteCalls = ArmCalls = CreateTimerCalls = CloseTimerCalls = 0;
        }
        static PTP_TIMER CreateTimer(PTP_TIMER_CALLBACK callback, void* context, PTP_CALLBACK_ENVIRON environment) noexcept
        {
            ++CreateTimerCalls; Callback = callback; Context = context;
            Timer = WindowsOperations::CreateTimer(callback, context, environment);
            return Timer;
        }
        static void CloseTimer(PTP_TIMER timer) noexcept
        {
            ++CloseTimerCalls; WindowsOperations::CloseTimer(timer);
        }
        static DWORD Wait(HANDLE, DWORD budget) noexcept { ++WaitCalls; LastWaitBudget = budget; return WaitResult; }
        static RPC_STATUS Cancel(RPC_ASYNC_STATE*) noexcept { ++CancelCalls; return CancelResult; }
        static RPC_STATUS Status(RPC_ASYNC_STATE*) noexcept { ++StatusCalls; return StatusResult; }
        static RPC_STATUS Complete(RPC_ASYNC_STATE*, RPC_STATUS* reply) noexcept
        { ++CompleteCalls; *reply = ReplyResult; return CompleteResult; }
        static void Arm(PTP_TIMER) noexcept { ++ArmCalls; }
        static void FireReaper()
        {
            auto callback = Callback; auto context = Context; auto timer = Timer;
            if (!callback || !context || !timer) throw std::runtime_error("missing captured reaper callback");
            callback(nullptr, context, timer);
            if (CloseTimerCalls) { Callback = nullptr; Context = nullptr; Timer = nullptr; }
        }
    };
    using TestCall = Call<Input, Output, FakeOperations>;
    unsigned Checks = 0, Failures = 0;
    void Check(bool condition, char const* name)
    {
        ++Checks;
        if (condition) return;
        ++Failures; std::cerr << "FAIL: " << name << '\n';
    }
    struct Binding
    {
        RPC_BINDING_HANDLE Value = nullptr;
        Binding()
        {
            RPC_WSTR text = nullptr;
            wchar_t protocolText[] = L"ncalrpc";
            wchar_t endpointText[] = L"NanaBox.AsyncLifetime.NoServer";
            auto status = ::RpcStringBindingComposeW(nullptr, reinterpret_cast<RPC_WSTR>(protocolText), nullptr,
                reinterpret_cast<RPC_WSTR>(endpointText), nullptr, &text);
            if (status != RPC_S_OK) throw std::runtime_error("RpcStringBindingComposeW failed");
            status = ::RpcBindingFromStringBindingW(text, &Value); ::RpcStringFreeW(&text);
            if (status != RPC_S_OK) throw std::runtime_error("RpcBindingFromStringBindingW failed");
        }
        ~Binding() { if (Value) ::RpcBindingFree(&Value); }
    };
    struct Sid
    {
        std::array<BYTE, SECURITY_MAX_SID_SIZE> Bytes{}; DWORD Size = static_cast<DWORD>(Bytes.size());
        Sid() { if (!::CreateWellKnownSid(WinLocalSystemSid, nullptr, Bytes.data(), &Size)) throw std::runtime_error("CreateWellKnownSid failed"); }
    };
    std::unique_ptr<TestCall> Create(Binding const& binding, Sid const& sid)
    {
        std::unique_ptr<TestCall> call;
        auto status = TestCall::Create(binding.Value, const_cast<BYTE*>(sid.Bytes.data()), call);
        if (status != RPC_S_OK || !call) throw std::runtime_error("production async call Create failed");
        return call;
    }
    void TimeoutRetainsBuffersUntilFinalCompletion(Binding const& binding, Sid const& sid)
    {
        FakeOperations::Reset(); Output::Destroyed = 0;
        auto call = Create(binding, sid); call->Output.Value = 42;
        FakeOperations::CancelResult = RPC_S_CALL_FAILED;
        auto status = TestCall::Finish(call, RPC_S_OK, 1);
        Check(status == RPC_S_CALL_CANCELLED && !call, "timeout returns to caller and transfers ownership");
        Check(FakeOperations::WaitCalls == 1 && FakeOperations::CancelCalls == 1 && FakeOperations::ArmCalls == 1,
            "timeout waits once, cancels once, and schedules reaping");
        Check(FakeOperations::LastWaitBudget == 1, "caller wait uses the exact finite timeout budget");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "timed-out NDR output and slot remain retained");

        FakeOperations::FireReaper();
        Check(FakeOperations::StatusCalls == 1 && FakeOperations::CompleteCalls == 0 && FakeOperations::ArmCalls == 2,
            "pending RPC is retained and reaper is rearmed");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "pending callback does not free output or slot");

        FakeOperations::StatusResult = RPC_S_OK;
        FakeOperations::CompleteResult = RPC_S_ASYNC_CALL_PENDING;
        FakeOperations::FireReaper();
        Check(FakeOperations::CompleteCalls == 1 && FakeOperations::ArmCalls == 3,
            "completion-pending result is rearmed without final cleanup");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "completion-pending output remains alive");

        FakeOperations::CompleteResult = RPC_S_OK;
        FakeOperations::ReplyResult = RPC_S_OK;
        FakeOperations::FireReaper();
        Check(FakeOperations::CompleteCalls == 2 && FakeOperations::CloseTimerCalls == 1,
            "terminal completion closes timer exactly once");
        Check(Output::Destroyed == 1 && OutstandingCalls == 0, "terminal completion releases output and slot exactly once");
        Check(FakeOperations::Callback == nullptr, "final callback context is no longer retained");
    }
    void ResponseAndStartFailure(Binding const& binding, Sid const& sid)
    {
        FakeOperations::Reset(); Output::Destroyed = 0;
        {
            auto call = Create(binding, sid); FakeOperations::WaitResult = WAIT_OBJECT_0;
            FakeOperations::ReplyResult = RPC_S_OK;
            auto result = TestCall::Finish(call, RPC_S_OK, 500);
            Check(result == RPC_S_OK && call, "ready response completes synchronously");
            Check(FakeOperations::CancelCalls == 0 && FakeOperations::ArmCalls == 0 && FakeOperations::CompleteCalls == 1,
                "response-winning path does not cancel or schedule reaper");
        }
        Check(Output::Destroyed == 1 && FakeOperations::CloseTimerCalls == 1 && OutstandingCalls == 0,
            "synchronous response path cleans up once");

        FakeOperations::Reset(); Output::Destroyed = 0;
        auto failed = Create(binding, sid);
        auto result = TestCall::Finish(failed, RPC_S_SERVER_UNAVAILABLE, 500);
        Check(result == RPC_S_SERVER_UNAVAILABLE && FakeOperations::WaitCalls == 0 && FakeOperations::CancelCalls == 0 &&
            FakeOperations::CompleteCalls == 0, "stub-start failure skips asynchronous completion and cancellation");
        failed.reset();
        Check(Output::Destroyed == 1 && FakeOperations::CloseTimerCalls == 1 && OutstandingCalls == 0,
            "failed start releases output, timer and slot");
    }
    void WaitFailureAndCompletePending(Binding const& binding, Sid const& sid)
    {
        FakeOperations::Reset(); Output::Destroyed = 0;
        auto call = Create(binding, sid); FakeOperations::WaitResult = WAIT_FAILED;
        FakeOperations::CancelResult = RPC_S_CALL_FAILED;
        auto result = TestCall::Finish(call, RPC_S_OK, 500);
        Check(result == RPC_S_CALL_CANCELLED && !call && FakeOperations::CancelCalls == 1,
            "wait failure returns bounded cancellation and transfers ownership");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "wait failure retains NDR output");
        FakeOperations::StatusResult = RPC_S_OK; FakeOperations::CompleteResult = RPC_S_ASYNC_CALL_PENDING;
        FakeOperations::FireReaper();
        Check(Output::Destroyed == 0 && OutstandingCalls == 1 && FakeOperations::ArmCalls == 2,
            "complete pending after wait failure keeps context alive");
        FakeOperations::CompleteResult = RPC_S_OK; FakeOperations::FireReaper();
        Check(Output::Destroyed == 1 && FakeOperations::CloseTimerCalls == 1 && OutstandingCalls == 0,
            "wait-failure path finalizes and releases once");

        FakeOperations::Reset(); Output::Destroyed = 0;
        call = Create(binding, sid); FakeOperations::WaitResult = WAIT_OBJECT_0;
        FakeOperations::CompleteResult = RPC_S_ASYNC_CALL_PENDING;
        result = TestCall::Finish(call, RPC_S_OK, 500);
        Check(result == RPC_S_CALL_CANCELLED && !call && FakeOperations::CancelCalls == 1 && FakeOperations::ArmCalls == 1,
            "completion-pending after response signal is retained and cancelled");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "response-signal race retains output");
        FakeOperations::StatusResult = RPC_S_OK; FakeOperations::CompleteResult = RPC_S_OK;
        FakeOperations::FireReaper();
        Check(Output::Destroyed == 1 && FakeOperations::CloseTimerCalls == 1 && OutstandingCalls == 0,
            "response-signal race has one final cleanup");
    }
    void TimeoutResponseRace(Binding const& binding, Sid const& sid)
    {
        FakeOperations::Reset(); Output::Destroyed = 0;
        auto call = Create(binding, sid);
        FakeOperations::WaitResult = WAIT_TIMEOUT;
        FakeOperations::CancelResult = RPC_S_CALL_FAILED;
        // The response reaches terminal RPC state immediately after the wait
        // reports timeout and before cancellation/reaping takes effect.
        FakeOperations::StatusResult = RPC_S_OK;
        FakeOperations::CompleteResult = RPC_S_OK;
        auto result = TestCall::Finish(call, RPC_S_OK, 1);
        Check(result == RPC_S_CALL_CANCELLED && !call, "deadline-winning response race still returns timeout");
        Check(Output::Destroyed == 0 && OutstandingCalls == 1, "response race retains output after caller returns");
        FakeOperations::FireReaper();
        Check(FakeOperations::CancelCalls == 1 && FakeOperations::CompleteCalls == 1,
            "late response race cancels and completes exactly once");
        Check(Output::Destroyed == 1 && FakeOperations::CloseTimerCalls == 1 && OutstandingCalls == 0,
            "late response race has one terminal cleanup");
    }
    void OutstandingCallLimit(Binding const& binding, Sid const& sid)
    {
        FakeOperations::Reset(); Output::Destroyed = 0;
        std::vector<std::unique_ptr<TestCall>> pending;
        pending.reserve(MaximumOutstandingCalls);
        for (unsigned index = 0; index < MaximumOutstandingCalls; ++index) pending.push_back(Create(binding, sid));
        auto timers = FakeOperations::CreateTimerCalls;
        std::unique_ptr<TestCall> rejected;
        auto status = TestCall::Create(binding.Value, const_cast<BYTE*>(sid.Bytes.data()), rejected);
        Check(status == RPC_S_OUT_OF_RESOURCES && !rejected, "64 retained calls reject the next Create");
        Check(FakeOperations::CreateTimerCalls == timers && OutstandingCalls == MaximumOutstandingCalls,
            "slot limit rejects before timer/start setup");
        pending.clear();
        Check(Output::Destroyed == MaximumOutstandingCalls && OutstandingCalls == 0 &&
            FakeOperations::CloseTimerCalls == MaximumOutstandingCalls, "slot limit cleanup releases all resources once");
    }
}

int main()
{
    try
    {
        Binding binding; Sid sid;
        TimeoutRetainsBuffersUntilFinalCompletion(binding, sid);
        ResponseAndStartFailure(binding, sid);
        WaitFailureAndCompletePending(binding, sid);
        TimeoutResponseRace(binding, sid);
        OutstandingCallLimit(binding, sid);
    }
    catch (std::exception const& error) { ++Failures; std::cerr << "UNCAUGHT: " << error.what() << '\n'; }
    std::cout << "Checks: " << Checks << ", failures: " << Failures << '\n';
    return Failures ? 1 : 0;
}
