#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    int Checks = 0;
    int Failures = 0;
    void Check(bool condition, char const* name)
    {
        ++Checks;
        if (condition) return;
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }

    struct Policy
    {
        std::string Start = "Nothing";
        std::string Stop = "Shutdown";
        unsigned StopTimeoutSeconds = 120;
        bool ForceOnTimeout = false;
    };

    bool ShouldStart(Policy const& policy, bool wasRunning)
    {
        return policy.Start == "Start" || (policy.Start == "StartIfRunning" && wasRunning);
    }

    struct FakeOwner
    {
        bool Alive = true;
        bool ExitObserved = false;
        bool ControlCompletes = false;
        bool HcsTerminationConfirmed = false;
        bool ForcedExitObserved = false;
        std::string Phase = "Running";
        std::string LastError;
        std::vector<std::string> Commands;
    };

    bool StopWithFakeOwner(Policy const& policy, FakeOwner& owner)
    {
        if (!owner.Alive) return true;
        auto command = policy.Stop == "TurnOff" ? "ForcePowerOff" : policy.Stop == "Save" ? "Save" : "Shutdown";
        owner.Commands.emplace_back(command);
        if (owner.ControlCompletes || owner.ExitObserved)
        {
            owner.Alive = false;
            owner.Phase = "Stopped";
            return true;
        }
        if (policy.Stop == "TurnOff" || policy.ForceOnTimeout)
        {
            owner.Commands.emplace_back("TerminateWorkerHcs");
            if (owner.HcsTerminationConfirmed)
            {
                owner.Commands.emplace_back("TerminateProcess");
                if (owner.ForcedExitObserved)
                {
                    owner.Alive = false;
                    owner.Phase = "Stopped";
                    return true;
                }
            }
            owner.LastError = "Forced stop is unconfirmed.";
            return false;
        }
        owner.LastError = "The virtual machine did not stop within its configured timeout.";
        return false;
    }

    struct LaunchGate
    {
        bool PendingCheckpointOperation = false;
        unsigned LaunchCalls = 0;

        bool TryColdBoot()
        {
            if (PendingCheckpointOperation) return false;
            ++LaunchCalls;
            return true;
        }
    };
}

int main()
{
    Check(!ShouldStart(Policy{"StartIfRunning"}, false), "StartIfRunning skips a previously stopped profile");
    Check(ShouldStart(Policy{"StartIfRunning"}, true), "StartIfRunning schedules a previously running profile");
    Check(ShouldStart(Policy{"Start"}, false), "Start schedules even when WasRunning is false");
    Check(!ShouldStart(Policy{"Nothing"}, true), "Nothing does not schedule startup");

    {
        FakeOwner owner;
        Check(!StopWithFakeOwner(Policy{}, owner), "ordinary shutdown timeout is reported as incomplete");
        Check(owner.Alive && owner.Phase == "Running" && !owner.LastError.empty(),
            "ordinary timeout retains and reports the actual running owner state");
        Check(owner.Commands == std::vector<std::string>{"Shutdown"}, "ordinary timeout does not force power off");
    }
    {
        FakeOwner owner;
        Policy policy; policy.ForceOnTimeout = true;
        owner.HcsTerminationConfirmed = true;
        owner.ForcedExitObserved = true;
        Check(StopWithFakeOwner(policy, owner), "configured timeout force waits for observed process exit");
        Check(!owner.Alive && owner.Phase == "Stopped" &&
            owner.Commands == std::vector<std::string>{"Shutdown", "TerminateWorkerHcs", "TerminateProcess"},
            "forced transition reports stopped only after exit observation");
    }
    {
        FakeOwner owner;
        Policy policy; policy.ForceOnTimeout = true;
        Check(!StopWithFakeOwner(policy, owner), "unconfirmed native termination leaves stop incomplete");
        Check(owner.Alive && owner.Phase == "Running" && !owner.LastError.empty() &&
            owner.Commands == std::vector<std::string>{"Shutdown", "TerminateWorkerHcs"},
            "unconfirmed native termination retains the worker without killing it");
    }
    {
        FakeOwner owner;
        Policy policy; policy.ForceOnTimeout = true;
        owner.HcsTerminationConfirmed = true;
        Check(!StopWithFakeOwner(policy, owner), "unconfirmed forced exit remains incomplete");
        Check(owner.Alive && owner.Phase == "Running" && !owner.LastError.empty(),
            "unconfirmed force retains actual running state and reports failure");
    }
    {
        FakeOwner owner; owner.ExitObserved = true;
        Check(StopWithFakeOwner(Policy{}, owner) && owner.Phase == "Stopped",
            "observed ordinary shutdown exit transitions to stopped");
    }
    {
        FakeOwner owner;
        Policy policy; policy.Stop = "TurnOff";
        owner.HcsTerminationConfirmed = true;
        owner.ForcedExitObserved = true;
        Check(StopWithFakeOwner(policy, owner) &&
            owner.Commands == std::vector<std::string>{"ForcePowerOff", "TerminateWorkerHcs", "TerminateProcess"},
            "TurnOff uses forced power command and confirms exit");
    }

    LaunchGate pending{true};
    Check(!pending.TryColdBoot() && pending.LaunchCalls == 0,
        "pending native checkpoint transaction rejects cold boot before launch");
    LaunchGate clear{false};
    Check(clear.TryColdBoot() && clear.LaunchCalls == 1, "clear checkpoint state permits cold boot");

    std::cout << "Runtime lifecycle synthetic checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
