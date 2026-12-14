#include "../NanaBox/GuestCacheReclaimController.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    using namespace std::chrono_literals;
    using Snapshot = NanaBox::GuestCacheReclaimSnapshot;
    struct Call
    {
        bool Enable;
        bool SawStop;
    };

    std::mutex Gate;
    std::condition_variable Changed;
    std::vector<Call> Calls;
    bool BlockNextEnable = false;
    bool EnableEntered = false;
    bool ReleaseEnable = false;
    bool EnableResult = true;

    bool WaitFor(std::function<bool()> predicate, std::chrono::milliseconds budget = 2500ms)
    {
        auto until = std::chrono::steady_clock::now() + budget;
        std::unique_lock lock(Gate);
        while (!predicate())
        {
            auto now = std::chrono::steady_clock::now();
            if (now >= until) return false;
            Changed.wait_until(lock, (std::min)(until, now + 20ms));
        }
        return true;
    }

    void ResetStub()
    {
        std::lock_guard lock(Gate);
        Calls.clear();
        BlockNextEnable = false;
        EnableEntered = false;
        ReleaseEnable = false;
        EnableResult = true;
    }

    bool CallsEqual(std::initializer_list<bool> expected)
    {
        std::lock_guard lock(Gate);
        if (Calls.size() != expected.size())
        {
            std::cerr << "calls actual=" << Calls.size() << " expected=" << expected.size() << " sequence=";
            for (auto const& call : Calls) std::cerr << (call.Enable ? 'E' : 'D');
            std::cerr << '\n';
            return false;
        }
        auto call = Calls.begin();
        for (bool enable : expected)
        {
            if (call->Enable != enable)
            {
                std::cerr << "call sequence mismatch actual=";
                for (auto const& item : Calls) std::cerr << (item.Enable ? 'E' : 'D');
                std::cerr << '\n';
                return false;
            }
            ++call;
        }
        return true;
    }

    void Check(bool condition, char const* label, unsigned& checks, unsigned& failures)
    {
        ++checks;
        if (condition) return;
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }

    bool WaitCalls(std::size_t count)
    {
        return WaitFor([&] { return Calls.size() >= count; });
    }

    void TestInitialSuspendedOnlyDisables(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        {
            NanaBox::GuestCacheReclaimController controller(winrt::guid{});
            Check(WaitCalls(1), "initial suspended controller confirms guest disabled", checks, failures);
            Check(CallsEqual({false}), "initial suspended controller sends only disable", checks, failures);
        }
        Check(CallsEqual({false}), "destroying never-enabled controller sends no redundant disable", checks, failures);
    }

    void TestUnsuspendResetsBeforeEnable(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        NanaBox::GuestCacheReclaimController controller(winrt::guid{});
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "initial disable completes before unsuspend", checks, failures);
        controller.SetSuspended(false);
        Check(WaitCalls(3), "unsuspend performs reset disable then enable", checks, failures);
        Check(CallsEqual({false, false, true}), "unsuspend reset ordering is disable, disable, enable", checks, failures);
        Check(WaitFor([&] { return controller.Status().value("GuestMode", "") == "DropCache"; }),
            "enable reply reaches status", checks, failures);
    }

    void TestPolicyOffAndPauseResume(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        NanaBox::GuestCacheReclaimController controller(winrt::guid{});
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "initial guest disable is confirmed before enabling", checks, failures);
        controller.SetSuspended(false);
        Check(WaitCalls(3), "active controller resets then enables", checks, failures);
        Check(WaitFor([&] { return controller.Status().value("GuestMode", "") == "DropCache"; }),
            "active lease is acknowledged before policy is disabled", checks, failures);
        controller.SetEnabled(false);
        Check(WaitCalls(4), "policy off requests guest disable", checks, failures);
        Check(CallsEqual({false, false, true, false}), "policy off sends a disable after enable", checks, failures);
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "policy off records confirmed guest disable", checks, failures);

        controller.SetSuspended(true);
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "pause while policy is off reconfirms disabled state", checks, failures);
        Check(CallsEqual({false, false, true, false, false}),
            "pausing while policy is off sends a disable", checks, failures);

        controller.SetEnabled(true);
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "enabling policy while suspended reconfirms guest disable", checks, failures);
        Check(CallsEqual({false, false, true, false, false, false}),
            "enabling policy while suspended sends only a disable", checks, failures);

        controller.SetSuspended(false);
        Check(WaitFor([&] { return controller.Status().value("State", "") == "WaitingForIdle" &&
            controller.Status().value("GuestMode", "") == "DropCache"; }),
            "resume resets and acknowledges the enabled lease", checks, failures);
        Check(CallsEqual({false, false, true, false, false, false, false, true}),
            "resume sends a reset disable before enable", checks, failures);
    }

    void TestStaleInflightReplyIgnored(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        {
            std::lock_guard lock(Gate);
            BlockNextEnable = true;
        }
        NanaBox::GuestCacheReclaimController controller(winrt::guid{});
        Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
            "initial guest disable is confirmed before in-flight test", checks, failures);
        controller.SetSuspended(false);
        Check(WaitFor([] { return EnableEntered; }), "enable RPC enters controllable in-flight stub", checks, failures);
        controller.SetEnabled(false);
        {
            std::lock_guard lock(Gate);
            ReleaseEnable = true;
        }
        Changed.notify_all();
        Check(WaitCalls(4), "new revision sends disable after stale enable completes", checks, failures);
        Check(CallsEqual({false, false, true, false}), "stale enable is followed by current disable", checks, failures);
        Check(WaitFor([&] { return controller.Status().value("State", "") == "Disabled" &&
            controller.Status().value("GuestDisabledConfirmed", false); }),
            "stale enabled reply does not overwrite disabled status", checks, failures);
    }

    void TestTeardownBestEffortDisable(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        {
            NanaBox::GuestCacheReclaimController controller(winrt::guid{});
            Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
                "initial guest disable is confirmed before teardown test", checks, failures);
            controller.SetSuspended(false);
            Check(WaitFor([&] { return controller.Status().value("GuestMode", "") == "DropCache"; }),
                "controller has acknowledged an enabled lease", checks, failures);
        }
        Check(CallsEqual({false, false, true, false}), "teardown sends best-effort disable after acknowledged enable", checks, failures);
    }

    void TestTeardownAfterUnknownEnableOutcome(unsigned& checks, unsigned& failures)
    {
        ResetStub();
        {
            std::lock_guard lock(Gate);
            BlockNextEnable = true; // Stop cancels the reply after the request reaches the stub.
        }
        {
            NanaBox::GuestCacheReclaimController controller(winrt::guid{});
            Check(WaitFor([&] { return controller.Status().value("GuestDisabledConfirmed", false); }),
                "unknown-outcome test starts after confirmed guest disable", checks, failures);
            controller.SetSuspended(false);
            Check(WaitFor([] { return EnableEntered; }),
                "enable request reaches the stub before teardown cancels its reply", checks, failures);
        }
        {
            std::lock_guard lock(Gate);
            Check(Calls.size() >= 3 && Calls[2].Enable && Calls[2].SawStop,
                "in-flight enable was stopped with an unknown guest outcome", checks, failures);
        }
        Check(CallsEqual({false, false, true, false}),
            "teardown sends best-effort disable after an unacknowledged enable attempt", checks, failures);
    }
}

std::optional<NanaBox::GuestCacheReclaimSnapshot> NanaBox::RenewGuestCacheReclaim(
    winrt::guid const&, bool enable, std::atomic<bool> const& stop) noexcept
{
    std::unique_lock lock(Gate);
    Calls.push_back({enable, stop.load()});
    Changed.notify_all();
    if (enable && BlockNextEnable)
    {
        BlockNextEnable = false;
        EnableEntered = true;
        Changed.notify_all();
        while (!ReleaseEnable && !stop.load()) Changed.wait_for(lock, 20ms);
    }
    Calls.back().SawStop = stop.load();
    if (stop.load()) return {};
    if (enable && !EnableResult) return {};
    return Snapshot{enable ? "DropCache" : "Disabled", enable ? "WaitingForIdle" : "Disabled", 0, 0, 0};
}

int main()
{
    unsigned checks = 0, failures = 0;
    try
    {
        TestInitialSuspendedOnlyDisables(checks, failures);
        TestUnsuspendResetsBeforeEnable(checks, failures);
        TestPolicyOffAndPauseResume(checks, failures);
        TestStaleInflightReplyIgnored(checks, failures);
        TestTeardownBestEffortDisable(checks, failures);
        TestTeardownAfterUnknownEnableOutcome(checks, failures);
    }
    catch (std::exception const& error)
    {
        ++failures;
        std::cerr << "UNEXPECTED: " << error.what() << '\n';
    }
    std::cout << "GuestCacheReclaimController checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
