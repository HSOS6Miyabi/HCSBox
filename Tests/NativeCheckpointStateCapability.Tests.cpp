#include "NativeCheckpointStateCapability.h"
#include <iostream>
#include <string>

namespace
{
    struct Configuration
    {
        std::string GuestStateFile,RuntimeStateFile,SaveStateFile;
    };
    using Json=nlohmann::json;
    int Checks=0,Failures=0;
    void Check(bool value,char const* name)
    {++Checks;if(value)return;++Failures;std::cerr<<"FAIL: "<<name<<'\n';}
    template<class Action> bool Rejects(Action&& action)
    {try{action();}catch(...){return true;}return false;}

    void TestOnlineCapabilityMatrix()
    {
        Configuration transient{};
        Check(NanaBox::SupportsNativeOnlineProductionStateCapture(transient),
            "guest and runtime state both transient supports online production capture");
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineProductionStateCapture(transient);}),
            "Require accepts fully transient guest/runtime state");
        Configuration guestPersistent{"guest.state","",""};
        Configuration runtimePersistent{"","runtime.state",""};
        Configuration bothPersistent{"guest.state","runtime.state",""};
        Check(!NanaBox::SupportsNativeOnlineProductionStateCapture(guestPersistent),
            "persistent guest state disables online production capture");
        Check(!NanaBox::SupportsNativeOnlineProductionStateCapture(runtimePersistent),
            "persistent runtime state disables online production capture");
        Check(!NanaBox::SupportsNativeOnlineProductionStateCapture(bothPersistent),
            "both persistent state paths disable online production capture");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineProductionStateCapture(guestPersistent);}),
            "Require rejects persistent guest state");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineProductionStateCapture(runtimePersistent);}),
            "Require rejects persistent runtime state");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineProductionStateCapture(bothPersistent);}),
            "Require rejects both persistent state paths");
        Check(std::string(NanaBox::NativeOnlineProductionStateLimitation).find("Shut down")!=std::string::npos,
            "limitation message explains the safe stopped alternative");
    }
    void TestWitnessMatchesFrozenConfiguration()
    {
        Configuration transient{};
        auto witness=NanaBox::NativeCheckpointStateCaptureWitness(transient);
        Check(witness==Json{{"Version",1},{"GuestState","Transient"},{"RuntimeState","Transient"},{"MemoryState","Absent"}},
            "transient configuration produces the exact three-part capture witness");
        Check(!Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(witness,transient);}),
            "valid transient witness is accepted");

        Configuration captured{"guest.copy","runtime.copy","memory.vmrs"};
        auto capturedWitness=NanaBox::NativeCheckpointStateCaptureWitness(captured);
        Check(capturedWitness==Json{{"Version",1},{"GuestState","Captured"},{"RuntimeState","Captured"},{"MemoryState","Captured"}},
            "persistent guest/runtime and memory paths map to captured witness states");
        Check(!Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(capturedWitness,captured);}),
            "valid captured witness is accepted");

        auto forged=capturedWitness;forged["GuestState"]="Transient";
        Check(Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(forged,captured);}),
            "forged state claim is rejected");
        auto wrongVersion=capturedWitness;wrongVersion["Version"]="1";
        Check(Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(wrongVersion,captured);}),
            "witness field type mismatch is rejected");
        auto floatingVersion=capturedWitness;floatingVersion["Version"]=1.0;
        Check(Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(floatingVersion,captured);}),
            "floating-point Version is rejected even when numerically equal to integer one");
        auto wrongStateType=capturedWitness;wrongStateType["RuntimeState"]=true;
        Check(Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(wrongStateType,captured);}),
            "witness state type mismatch is rejected");
        auto extra=capturedWitness;extra["ClaimedConsistent"]=true;
        Check(Rejects([&]{NanaBox::RequireNativeCheckpointStateCaptureWitness(extra,captured);}),
            "unexpected witness fields are rejected");
    }
    void TestPendingOnlineCaptureCannotDiscardPersistentState()
    {
        Configuration transient{},transientFrozen{};
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(transient,transientFrozen);}),
            "pending online capture accepts an originally transient configuration");
        Configuration guest{"guest.state","",""},guestCleared{};
        Configuration runtime{"","runtime.state",""},runtimeCleared{};
        Configuration both{"guest.state","runtime.state",""},bothCleared{};
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(guest,guestCleared);}),
            "pending online capture rejects a persistent guest state path cleared from frozen configuration");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(runtime,runtimeCleared);}),
            "pending online capture rejects a persistent runtime state path cleared from frozen configuration");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(both,bothCleared);}),
            "pending online capture rejects clearing both persistent state paths");
        Configuration retainedGuest{"guest.state","",""};
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(guest,retainedGuest);}),
            "pending capture permits a nonempty guest state path retained in the checkpoint config");
        Configuration retainedRuntime{"","runtime.state",""};
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRetainedState(runtime,retainedRuntime);}),
            "pending capture permits a nonempty runtime state path retained in the checkpoint config");
    }
    void TestLegacyRestoreDoesNotClaimOmittedState()
    {
        Configuration frozenTransient{},currentTransient{};
        Check(!Rejects([&]{NanaBox::RequireNativeLegacyCheckpointStateRestore(frozenTransient,currentTransient);}),
            "legacy restore accepts when current configuration also has no persistent state");
        Configuration frozenMissingGuest{},currentGuest{"guest.state","",""};
        Configuration frozenMissingRuntime{},currentRuntime{"","runtime.state",""};
        Check(Rejects([&]{NanaBox::RequireNativeLegacyCheckpointStateRestore(frozenMissingGuest,currentGuest);}),
            "legacy restore rejects missing guest state used by current configuration");
        Check(Rejects([&]{NanaBox::RequireNativeLegacyCheckpointStateRestore(frozenMissingRuntime,currentRuntime);}),
            "legacy restore rejects missing runtime state used by current configuration");
        Configuration frozenMissingBoth{},currentBoth{"guest.state","runtime.state",""};
        Check(Rejects([&]{NanaBox::RequireNativeLegacyCheckpointStateRestore(frozenMissingBoth,currentBoth);}),
            "legacy restore rejects omission of both current persistent state files");
        Configuration frozenCaptured{"checkpoint-guest.copy","checkpoint-runtime.copy",""};
        Check(!Rejects([&]{NanaBox::RequireNativeLegacyCheckpointStateRestore(frozenCaptured,currentBoth);}),
            "legacy restore permits captured nonempty state paths without requiring identical path strings");
    }
}

int main()
{
    TestOnlineCapabilityMatrix();
    TestWitnessMatchesFrozenConfiguration();
    TestPendingOnlineCaptureCannotDiscardPersistentState();
    TestLegacyRestoreDoesNotClaimOmittedState();
    std::cout<<"Native checkpoint state capability checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
