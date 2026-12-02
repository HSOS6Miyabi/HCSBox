#include <Windows.h>
#include <objbase.h>
#include "VirtualPciForcePower.h"
#include <iostream>
#include <stdexcept>
#include <string>

using NanaBox::VirtualPciLive::Json;
using NanaBox::VirtualPciLive::RequestEpochForcePowerOff;

namespace
{
int checks = 0;
void Check(bool value, char const* message)
{
    ++checks;
    if (!value) throw std::runtime_error(message);
}

struct RuntimeProofModel
{
    std::string RuntimeId = "22222222-2222-4222-8222-222222222222";
    std::uint64_t Generation = 7;
    std::uint64_t ProofGeneration = 0;
    std::uint64_t ExitedGeneration = 0;
    std::string ProofRuntimeId;
    bool Owned = true;
    bool Running = true;
    bool Accepted = false;
    bool GenericPowerFence = false;

    bool HasAcceptedForCurrentEpoch() const noexcept
    {
        return Accepted && ProofGeneration == Generation && ProofRuntimeId == RuntimeId;
    }
    void Prepare()
    {
        if (Accepted) throw std::runtime_error("accepted termination still owns its original epoch");
        ProofRuntimeId = RuntimeId;
        ProofGeneration = Generation;
    }
    void ObserveAccepted(std::uint64_t generation) noexcept
    {
        if (ProofGeneration == generation && Generation == generation)
        {
            Accepted = true;
            GenericPowerFence = true;
        }
    }
    bool AcceptExit(std::uint64_t generation)
    {
        if (generation != Generation || !Owned) return false;
        ExitedGeneration = generation;
        if (ProofGeneration == generation && ProofRuntimeId == RuntimeId)
        {
            Accepted = false;
            ProofGeneration = 0;
            ProofRuntimeId.clear();
        }
        Running = false;
        GenericPowerFence = false;
        return true;
    }
    bool Start() const noexcept { return !Accepted; }
};

Json Owner(RuntimeProofModel const& state)
{
    return Json{{"RuntimeId", state.RuntimeId}, {"ProcessId", 4321},
        {"ProcessCreationTime", 987654}, {"Generation", state.Generation}};
}
Json Request(RuntimeProofModel const& state)
{
    auto owner = Owner(state);
    return Json{{"Version", 1}, {"Action", "ForcePowerOff"}, {"Confirmed", true},
        {"RuntimeId", state.RuntimeId}, {"VmIdentity", "same-kernel-id"},
        {"Epoch", state.Generation}, {"OwnerInstance", owner}};
}

template<typename Force>
Json Submit(RuntimeProofModel const& state, bool accepted, Force&& force)
{
    auto owner = Owner(state);
    return RequestEpochForcePowerOff(Request(state), state.RuntimeId, "same-kernel-id",
        state.Generation, owner, state.Owned, state.Running, accepted, true,
        std::forward<Force>(force));
}
}

int main()
try
{
    // A graceful shutdown/save fence is not accepted-termination proof.
    RuntimeProofModel graceful;
    graceful.GenericPowerFence = true;
    int gracefulSubmits = 0;
    auto gracefulReply = Submit(graceful, graceful.HasAcceptedForCurrentEpoch(), [&]
    {
        ++gracefulSubmits;
        graceful.Prepare();
        graceful.ObserveAccepted(graceful.Generation);
    });
    Check(gracefulSubmits == 1 && gracefulReply.at("TerminationRequested").get<bool>() &&
        gracefulReply.at("TerminationAlreadyAccepted").get<bool>() == false,
        "generic graceful/save fence suppressed or misreported force termination");

    // Native immediate rejection does not run the accepted callback; a new
    // request against the same owner may submit again.
    RuntimeProofModel retry;
    int attempts = 0;
    auto submitWithRejectThenUnknown = [&]
    {
        ++attempts;
        retry.Prepare();
        if (attempts == 1) throw std::runtime_error("HcsTerminate rejected synchronously");
        retry.ObserveAccepted(retry.Generation); // accepted callback, before wait
        throw std::runtime_error("wait result unknown after accepted termination");
    };
    try { (void)Submit(retry, retry.HasAcceptedForCurrentEpoch(), submitWithRejectThenUnknown); }
    catch (...) {}
    Check(attempts == 1 && !retry.HasAcceptedForCurrentEpoch(),
        "synchronous rejection incorrectly recorded accepted termination");
    try { (void)Submit(retry, retry.HasAcceptedForCurrentEpoch(), submitWithRejectThenUnknown); }
    catch (...) {}
    Check(attempts == 2 && retry.HasAcceptedForCurrentEpoch(),
        "fresh retry after rejection did not record acceptance before unknown wait");
    auto afterUnknown = Submit(retry, retry.HasAcceptedForCurrentEpoch(), [&] { ++attempts; });
    Check(attempts == 2 && afterUnknown.at("TerminationAlreadyAccepted").get<bool>() &&
        !afterUnknown.at("RetireFence").get<bool>(),
        "accepted termination with unknown wait was resubmitted or retired early");

    // A stale exit notification cannot clear a proof for the current epoch.
    RuntimeProofModel epochs;
    epochs.RuntimeId = "33333333-3333-4333-8333-333333333333";
    epochs.Generation = 8;
    epochs.ProofRuntimeId = epochs.RuntimeId;
    epochs.ProofGeneration = epochs.Generation;
    epochs.Accepted = true;
    Check(!epochs.AcceptExit(7) && epochs.HasAcceptedForCurrentEpoch() &&
        epochs.ExitedGeneration == 0,
        "old epoch exit cleared or replaced the current accepted proof");

    // Start must retain the fence until the matching exit has retired proof.
    Check(!retry.Start() && retry.HasAcceptedForCurrentEpoch(),
        "startup discarded an accepted termination proof before matching exit");
    Check(retry.AcceptExit(retry.Generation) && !retry.HasAcceptedForCurrentEpoch() && retry.Start(),
        "matching epoch exit failed to retire proof and permit a fresh start");

    std::cout << "PASS " << checks << " accepted-termination sequence checks\n";
    return 0;
}
catch (std::exception const& error)
{
    std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
    return 1;
}
