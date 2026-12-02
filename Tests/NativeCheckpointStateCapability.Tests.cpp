#include "NativeCheckpointStateCapability.h"
#include "PowerTransition.h"
#include <iostream>
#include <string>
#include <vector>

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

    void TestProductionContinuationCaptureMatrix()
    {
        Check(!NanaBox::SupportsNativeProductionContinuationCapture(false,false),
            "ineligible state capture cannot create production continuation while running");
        Check(!NanaBox::SupportsNativeProductionContinuationCapture(false,true),
            "ineligible state capture cannot create production continuation while paused");
        Check(NanaBox::SupportsNativeProductionContinuationCapture(true,false),
            "eligible unpaused state capture supports production continuation");
        Check(!NanaBox::SupportsNativeProductionContinuationCapture(true,true),
            "eligible but paused state capture does not use production continuation path");
    }

    Json ContinuationOperation()
    {
        return {{"Id","op-1"},{"Kind","Create"},{"Payload",{
            {"ContinuationCapture",true},{"ContinuationSaved",true},{"PausedCutConfirmed",true},
            {"Consistency","GuestQuiesced"},{"ExpectedConfigurationContent","exact-config"},
            {"CreatedDisks",Json::array()}}}};
    }
    void TestProductionContinuationJournalGate()
    {
        auto operation=ContinuationOperation();
        Check(!Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(operation,"op-1","exact-config");}),
            "valid production continuation journal is accepted");
        for(auto key:{"ContinuationCapture","ContinuationSaved","PausedCutConfirmed"})
        {
            auto falseProof=operation;falseProof["Payload"][key]=false;
            Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(falseProof,"op-1","exact-config");}),
                "false continuation proof is rejected");
            auto mistyped=operation;mistyped["Payload"][key]="true";
            Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(mistyped,"op-1","exact-config");}),
                "non-boolean continuation proof is rejected");
        }
        auto wrongId=operation;
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(wrongId,"other-id","exact-config");}),
            "operation identity mismatch is rejected");
        auto wrongKind=operation;wrongKind["Kind"]="Restore";
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(wrongKind,"op-1","exact-config");}),
            "non-create operation is rejected");
        auto wrongContent=operation;
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(wrongContent,"op-1","changed-config");}),
            "configuration content mismatch is rejected");
        auto wrongConsistency=operation;wrongConsistency["Payload"]["Consistency"]="Offline";
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(wrongConsistency,"op-1","exact-config");}),
            "non-quiesced consistency is rejected");
        auto nonempty=operation;nonempty["Payload"]["CreatedDisks"].push_back(Json::object());
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(nonempty,"op-1","exact-config");}),
            "continuation with preexisting created disks is rejected");
        auto wrongType=operation;wrongType["Payload"]["CreatedDisks"]="empty";
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(wrongType,"op-1","exact-config");}),
            "non-array created-disk journal is rejected");
        auto next=operation;next["Payload"]["NextConfiguration"]=Json::object();
        Check(Rejects([&]{NanaBox::RequireNativeProductionContinuationJournal(next,"op-1","exact-config");}),
            "already-published next configuration is rejected");
    }

    struct TransitionLog
    {
        std::vector<std::string> Calls;
        NanaBox::SaveStateOperations Operations()
        {
            NanaBox::SaveStateOperations result;
            result.ResumeVm=[&]{Calls.emplace_back("Resume");};
            result.PauseVm=[&]{Calls.emplace_back("Pause");};
            result.DetachNetwork=[&]{Calls.emplace_back("DetachNetwork");};
            result.RestoreNetwork=[&]{Calls.emplace_back("RestoreNetwork");};
            result.DisableGpu=[&]{Calls.emplace_back("DisableGpu");};
            result.RestoreGpu=[&]{Calls.emplace_back("RestoreGpu");};
            result.Save=[&]{Calls.emplace_back("Save");};
            result.Publish=[&]{Calls.emplace_back("Publish");};
            result.Unpublish=[&]{Calls.emplace_back("Unpublish");};
            result.RemoveSave=[&]{Calls.emplace_back("RemoveSave");};
            result.Terminate=[&]{Calls.emplace_back("Terminate");};
            result.RollbackError=[&](char const*){Calls.emplace_back("RollbackError");};
            return result;
        }
    };
    bool CallsAre(std::vector<std::string> const& actual,std::initializer_list<char const*> expected)
    {
        if(actual.size()!=expected.size())return false;
        std::size_t index=0;for(auto value:expected)if(actual[index++]!=value)return false;
        return true;
    }
    void TestPublishedProductionContinuationFailurePreservesState()
    {
        {
            TransitionLog log;auto operations=log.Operations();
            operations.Publish=[&]{log.Calls.emplace_back("Publish");throw std::runtime_error("publish");};
            Check(Rejects([&]{NanaBox::SaveStateTransaction(false,false,false,operations,true);}),
                "publish failure is propagated with preservation enabled");
            Check(CallsAre(log.Calls,{"Pause","Save","Publish"}),
                "publish failure does not unpublish, remove saved state or resume after preservation gate");
        }
        {
            TransitionLog log;auto operations=log.Operations();
            operations.Terminate=[&]{log.Calls.emplace_back("Terminate");throw std::runtime_error("terminate");};
            Check(Rejects([&]{NanaBox::SaveStateTransaction(false,false,false,operations,true);}),
                "termination failure is propagated with preservation enabled");
            Check(CallsAre(log.Calls,{"Pause","Save","Publish","Terminate"}),
                "termination failure keeps published configuration and saved state without rollback");
        }
    }
    void TestSaveFailureStillUsesOriginalReverseRollback()
    {
        TransitionLog log;auto operations=log.Operations();
        operations.Save=[&]{log.Calls.emplace_back("Save");throw std::runtime_error("save");};
        Check(Rejects([&]{NanaBox::SaveStateTransaction(true,true,true,operations,true);}),
            "save failure is propagated before publication");
        Check(CallsAre(log.Calls,{"Resume","DetachNetwork","DisableGpu","Pause","Save","RemoveSave",
            "Resume","RestoreGpu","RestoreNetwork","Pause"}),
            "pre-publication save failure retains the original reverse-order rollback");
    }
    void TestDefaultPowerTransitionBehaviorRemainsUnchanged()
    {
        TransitionLog log;auto operations=log.Operations();
        operations.Publish=[&]{log.Calls.emplace_back("Publish");throw std::runtime_error("publish");};
        Check(Rejects([&]{NanaBox::SaveStateTransaction(false,false,false,operations);}),
            "default transition mode propagates publish failure");
        Check(CallsAre(log.Calls,{"Pause","Save","Publish","RemoveSave","Resume"}),
            "default false preserves legacy rollback on publication failure");
    }
}

int main()
{
    TestOnlineCapabilityMatrix();
    TestWitnessMatchesFrozenConfiguration();
    TestPendingOnlineCaptureCannotDiscardPersistentState();
    TestLegacyRestoreDoesNotClaimOmittedState();
    TestProductionContinuationCaptureMatrix();
    TestProductionContinuationJournalGate();
    TestPublishedProductionContinuationFailurePreservesState();
    TestSaveFailureStillUsesOriginalReverseRollback();
    TestDefaultPowerTransitionBehaviorRemainsUnchanged();
    std::cout<<"Native checkpoint state capability checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
