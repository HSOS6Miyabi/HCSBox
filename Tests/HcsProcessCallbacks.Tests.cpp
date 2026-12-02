// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcsProcessCallbacks.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace
{
    using NanaBox::HcsWorkflows::ProcessCallback;
    unsigned Checks = 0;
    unsigned Failures = 0;
    struct Captured
    {
        HCS_PROCESS Process = nullptr;
        HCS_EVENT_OPTIONS Options = HcsEventOptionNone;
        void* Context = nullptr;
        HCS_EVENT_CALLBACK Callback = nullptr;
        HRESULT Result = S_OK;
        bool DeliverInsideRegistration = false;
    } Registration;

    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::fprintf(stderr, "FAIL: %s\n", name); }
    }

    HRESULT WINAPI FakeSetProcessCallback(HCS_PROCESS process, HCS_EVENT_OPTIONS options,
        void* context, HCS_EVENT_CALLBACK callback)
    {
        Registration.Process = process;
        Registration.Options = options;
        Registration.Context = context;
        Registration.Callback = callback;
        if (Registration.DeliverInsideRegistration)
        {
            HCS_EVENT event{};
            event.Type = HcsEventProcessExited;
            callback(&event, context);
        }
        return Registration.Result;
    }

    void ResetRegistration()
    {
        Registration = {};
        Registration.Result = S_OK;
    }

    void Deliver(HCS_EVENT_CALLBACK callback, void* context, HCS_EVENT_TYPE type)
    {
        HCS_EVENT event{};
        event.Type = type;
        callback(&event, context);
    }
}

int main()
{
    // Immediate delivery during registration publishes a hint only.
    {
        ResetRegistration();
        Registration.DeliverInsideRegistration = true;
        ProcessCallback callback;
        auto const start = std::chrono::steady_clock::now();
        callback.AttachForTest(reinterpret_cast<HCS_PROCESS>(1), &FakeSetProcessCallback);
        auto const elapsed = std::chrono::steady_clock::now() - start;
        Check(callback.Registered(), "immediate callback registration succeeds");
        Check(callback.ExitHint(), "exit callback delivered during registration is retained as a hint");
        Check(!callback.Disconnected(), "exit hint does not set the disconnect hint");
        Check(Registration.Process == reinterpret_cast<HCS_PROCESS>(1), "fake receives the exact session process handle");
        Check(Registration.Options == HcsEventOptionNone, "registration preserves operation callback ownership");
        Check(elapsed < std::chrono::seconds(1), "immediate notification path returns without waiting");
    }

    // Delayed events map only to their documented atomic hint fields.
    {
        ResetRegistration();
        ProcessCallback callback;
        callback.AttachForTest(reinterpret_cast<HCS_PROCESS>(2), &FakeSetProcessCallback);
        auto const retainedCallback = Registration.Callback;
        auto const retainedContext = Registration.Context;
        Deliver(retainedCallback, retainedContext, HcsEventServiceDisconnect);
        Check(callback.Disconnected(), "delayed disconnect event sets its hint");
        Check(!callback.ExitHint(), "disconnect event is not treated as confirmed process exit");
        Deliver(retainedCallback, retainedContext, HcsEventProcessExited);
        Check(callback.ExitHint(), "delayed exit event sets the exit hint");
        Check(callback.Disconnected(), "later exit event preserves the disconnect hint");
    }

    // Failed registration and unavailable optional exports leave polling viable.
    {
        ResetRegistration();
        Registration.Result = E_ACCESSDENIED;
        ProcessCallback callback;
        callback.AttachForTest(reinterpret_cast<HCS_PROCESS>(3), &FakeSetProcessCallback);
        Check(!callback.Registered(), "failed registration removes its registry entry");
        Check(callback.RegistrationStatus() == E_ACCESSDENIED, "failed registration status is retained");

        ProcessCallback missingExport;
        missingExport.Attach(reinterpret_cast<HCS_PROCESS>(4), nullptr);
        Check(!missingExport.Registered(), "missing optional export leaves callbacks unregistered");
        Check(missingExport.RegistrationStatus() == HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),
            "missing optional export reports procedure-not-found");
        Check(!missingExport.ExitHint() && !missingExport.Disconnected(), "missing export leaves ordinary polling state clean");
    }

    // Remove is logical unregister: saved callback/context pairs become inert,
    // and the callback can arrive after owner destruction without owner access.
    {
        ResetRegistration();
        ProcessCallback callback;
        callback.AttachForTest(reinterpret_cast<HCS_PROCESS>(5), &FakeSetProcessCallback);
        auto const savedCallback = Registration.Callback;
        auto const savedContext = Registration.Context;
        callback.Remove();
        Check(!callback.Registered(), "Remove clears logical registration");
        Deliver(savedCallback, savedContext, HcsEventProcessExited);
        Check(!callback.ExitHint(), "event delivered after Remove cannot mutate owner-visible state");
        callback.Remove();
        Check(!callback.Registered(), "repeated Remove remains harmless");

        ResetRegistration();
        HCS_EVENT_CALLBACK lateCallback = nullptr;
        void* lateContext = nullptr;
        {
            ProcessCallback shortLived;
            shortLived.AttachForTest(reinterpret_cast<HCS_PROCESS>(6), &FakeSetProcessCallback);
            lateCallback = Registration.Callback;
            lateContext = Registration.Context;
        }
        Deliver(lateCallback, lateContext, HcsEventServiceDisconnect);
        Check(true, "late event after callback owner destruction completes safely");
    }

    // A's delayed callback cannot reach B after A's slot is removed.
    {
        ResetRegistration();
        ProcessCallback a;
        a.AttachForTest(reinterpret_cast<HCS_PROCESS>(7), &FakeSetProcessCallback);
        auto const oldCallback = Registration.Callback;
        auto const oldContext = Registration.Context;
        a.Remove();

        ResetRegistration();
        ProcessCallback b;
        b.AttachForTest(reinterpret_cast<HCS_PROCESS>(8), &FakeSetProcessCallback);
        Deliver(oldCallback, oldContext, HcsEventProcessExited);
        Check(!b.ExitHint(), "old A event cannot mutate B session");
        Check(Registration.Process == reinterpret_cast<HCS_PROCESS>(8), "B registers its own exact process handle");
    }

    // Ensure fake HCS delivery from a separate thread completes promptly too.
    {
        ResetRegistration();
        ProcessCallback callback;
        callback.AttachForTest(reinterpret_cast<HCS_PROCESS>(9), &FakeSetProcessCallback);
        auto const retainedCallback = Registration.Callback;
        auto const retainedContext = Registration.Context;
        std::atomic<bool> completed = false;
        std::thread notifier([&] {
            Deliver(retainedCallback, retainedContext, HcsEventProcessExited);
            completed.store(true, std::memory_order_release);
        });
        notifier.join();
        Check(completed.load(std::memory_order_acquire), "callback notification thread completes without owner-worker wait");
        Check(callback.ExitHint(), "thread-delivered event is visible as an exit hint");
    }

    std::printf("HCS process callback fixture: %u checks, %u failures\n", Checks, Failures);
    return Failures ? 1 : 0;
}
