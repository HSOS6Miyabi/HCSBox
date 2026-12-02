// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/FailedProductionSaveCleanup.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    constexpr char TargetIdentity[]="ram-backing-identity";
    constexpr char OtherIdentity[]="unrelated-disk-identity";

    struct CleanupState
    {
        bool TargetReferenceVerified=false;
        bool TargetDeleted=false;
        bool TargetReferenceReleased=false;
    };

    struct FakeEffects
    {
        bool PausedOwnerMatches=true;
        bool SourceConfigurationMatches=true;
        bool ExactRuntimeLeaseMatches=true;
        bool TargetIdentityMatches=true;
        bool TargetExists=true;
        bool FailDelete=false;
        bool ThrowAfterPersistedRelease=false;
        bool ThrowBeforeReleaseCommit=false;
        int DeleteCalls=0;
        int ReleaseCalls=0;
        std::vector<std::string> RuntimeLeaseReferences{TargetIdentity,OtherIdentity};
        std::vector<std::string> OtherLeaseReferences;
        std::vector<std::string> CatalogReferences;
        std::vector<std::string> Events;

        bool Has(std::vector<std::string> const& references,char const* identity)const
        {
            return std::find(references.begin(),references.end(),identity)!=references.end();
        }

        void RequirePausedOwner()
        {
            Events.emplace_back("owner");
            if(!PausedOwnerMatches)throw std::runtime_error("paused source owner mismatch");
        }

        void VerifyTargetReference(CleanupState const& state)
        {
            Events.emplace_back("reference");
            if(!SourceConfigurationMatches||!ExactRuntimeLeaseMatches)
                throw std::runtime_error("source configuration or runtime lease mismatch");
            if(Has(OtherLeaseReferences,TargetIdentity)||Has(CatalogReferences,TargetIdentity))
                throw std::runtime_error("another owner references the target");
            bool found=Has(RuntimeLeaseReferences,TargetIdentity);
            bool allowAlreadyReleased=state.TargetDeleted&&state.TargetReferenceVerified;
            if(!found&&!allowAlreadyReleased)
                throw std::runtime_error("target is not in the exact runtime lease");
        }

        void DeleteExactTarget()
        {
            Events.emplace_back("remove");
            ++DeleteCalls;
            if(!TargetExists||!TargetIdentityMatches||FailDelete)
                throw std::runtime_error("exact target deletion was not confirmed");
            TargetExists=false;
        }

        void ReleaseTargetReference()
        {
            Events.emplace_back("release");
            ++ReleaseCalls;
            if(ThrowBeforeReleaseCommit)
            {
                ThrowBeforeReleaseCommit=false;
                throw std::runtime_error("reference commit did not complete");
            }
            auto at=std::find(RuntimeLeaseReferences.begin(),RuntimeLeaseReferences.end(),TargetIdentity);
            if(at!=RuntimeLeaseReferences.end())RuntimeLeaseReferences.erase(at);
            if(ThrowAfterPersistedRelease)
            {
                ThrowAfterPersistedRelease=false;
                throw std::runtime_error("reference was persisted but commit readback failed");
            }
        }
    };

    int Checks=0;
    int Failures=0;

    void Check(bool value,char const* label)
    {
        ++Checks;
        if(!value)
        {
            ++Failures;
            std::cerr<<"FAIL: "<<label<<'\n';
        }
    }

    template<typename Action>
    bool Rejects(Action&& action)
    {
        try{action();return false;}
        catch(...){return true;}
    }

    void Complete(CleanupState& state,FakeEffects& effects)
    {
        NanaBox::CompleteFailedProductionSaveCleanup(state,
            [&]{effects.RequirePausedOwner();},
            [&]{effects.VerifyTargetReference(state);},
            [&]{effects.DeleteExactTarget();},
            [&]{effects.ReleaseTargetReference();});
    }

    void TestSuccessfulOrderAndIdempotence()
    {
        CleanupState state;
        FakeEffects effects;
        Complete(state,effects);
        Check(effects.Events==std::vector<std::string>{"owner","reference","remove","release"},
            "owner and exact reference proof precede deletion and reference release");
        Check(state.TargetReferenceVerified&&state.TargetDeleted&&state.TargetReferenceReleased,
            "successful cleanup records every completed step");
        Check(!effects.TargetExists&&effects.RuntimeLeaseReferences==std::vector<std::string>{OtherIdentity},
            "cleanup removes the target and preserves unrelated runtime references");

        effects.Events.clear();
        Complete(state,effects);
        Check(effects.Events.empty()&&effects.DeleteCalls==1&&effects.ReleaseCalls==1,
            "completed cleanup is idempotent and performs no further effects");
    }

    void TestOwnerAndReferenceFailuresRetainState()
    {
        CleanupState ownerState;
        FakeEffects ownerEffects;
        ownerEffects.PausedOwnerMatches=false;
        Check(Rejects([&]{Complete(ownerState,ownerEffects);}),
            "an unconfirmed paused owner rejects cleanup");
        Check(ownerEffects.Events==std::vector<std::string>{"owner"}&&!ownerState.TargetDeleted&&
            !ownerState.TargetReferenceVerified&&!ownerState.TargetReferenceReleased,
            "owner failure prevents reference verification, deletion and release");

        CleanupState referenceState;
        FakeEffects referenceEffects;
        referenceEffects.SourceConfigurationMatches=false;
        Check(Rejects([&]{Complete(referenceState,referenceEffects);}),
            "a changed source configuration rejects cleanup");
        Check(referenceEffects.Events==std::vector<std::string>{"owner","reference"}&&
            referenceEffects.TargetExists&&!referenceState.TargetDeleted&&!referenceState.TargetReferenceReleased,
            "reference failure leaves the target and lease intact");

        CleanupState missingState;
        FakeEffects missingEffects;
        missingEffects.RuntimeLeaseReferences={OtherIdentity};
        Check(Rejects([&]{Complete(missingState,missingEffects);}),
            "a missing target reference on first verification is rejected");
        Check(missingEffects.TargetExists&&!missingState.TargetReferenceVerified,
            "first-time missing reference does not authorize deletion");
    }

    void TestOtherOwnersBlockDeletion()
    {
        for(bool catalogOwner:{false,true})
        {
            CleanupState state;
            FakeEffects effects;
            if(catalogOwner)effects.CatalogReferences.emplace_back(TargetIdentity);
            else effects.OtherLeaseReferences.emplace_back(TargetIdentity);
            Check(Rejects([&]{Complete(state,effects);}),
                catalogOwner?"catalog ownership blocks cleanup":"another retained lease blocks cleanup");
            Check(effects.TargetExists&&!state.TargetDeleted&&!state.TargetReferenceReleased,
                "foreign ownership conflict retains the target and runtime lease reference");
        }
    }

    void TestTargetAndLeaseIdentityMismatchesRetainState()
    {
        CleanupState replacementState;
        FakeEffects replacementEffects;
        replacementEffects.TargetIdentityMatches=false;
        Check(Rejects([&]{Complete(replacementState,replacementEffects);}),
            "a replacement at the save path cannot be deleted as the original target");
        Check(replacementEffects.TargetExists&&replacementState.TargetReferenceVerified&&
            !replacementState.TargetDeleted&&!replacementState.TargetReferenceReleased&&
            replacementEffects.RuntimeLeaseReferences==std::vector<std::string>{TargetIdentity,OtherIdentity},
            "replacement identity mismatch retains the file and both runtime references");

        CleanupState leaseState;
        FakeEffects leaseEffects;
        leaseEffects.ExactRuntimeLeaseMatches=false;
        Check(Rejects([&]{Complete(leaseState,leaseEffects);}),
            "a different runtime lease cannot authorize cleanup");
        Check(leaseEffects.TargetExists&&!leaseState.TargetReferenceVerified&&!leaseState.TargetDeleted&&
            !leaseState.TargetReferenceReleased,
            "runtime lease mismatch retains the target and cleanup state");
    }

    void TestDeleteFailureCanRetry()
    {
        CleanupState state;
        FakeEffects effects;
        effects.FailDelete=true;
        Check(Rejects([&]{Complete(state,effects);}),"failed exact-target deletion rejects cleanup");
        Check(state.TargetReferenceVerified&&!state.TargetDeleted&&!state.TargetReferenceReleased&&
            effects.RuntimeLeaseReferences==std::vector<std::string>{TargetIdentity,OtherIdentity},
            "delete failure keeps the target identity referenced");

        effects.FailDelete=false;
        effects.Events.clear();
        Complete(state,effects);
        Check(state.TargetDeleted&&state.TargetReferenceReleased&&effects.DeleteCalls==2,
            "retry deletes the same target before releasing its reference");
        Check(effects.RuntimeLeaseReferences==std::vector<std::string>{OtherIdentity},
            "delete retry preserves unrelated references");
    }

    void TestPersistedThenThrewReleaseIsIdempotent()
    {
        CleanupState state;
        FakeEffects effects;
        effects.ThrowAfterPersistedRelease=true;
        Check(Rejects([&]{Complete(state,effects);}),
            "a readback exception after reference persistence remains visible");
        Check(state.TargetReferenceVerified&&state.TargetDeleted&&!state.TargetReferenceReleased&&
            effects.RuntimeLeaseReferences==std::vector<std::string>{OtherIdentity},
            "ambiguous release retains the unrelated reference and records confirmed deletion");

        effects.Events.clear();
        Complete(state,effects);
        Check(state.TargetReferenceReleased&&effects.DeleteCalls==1,
            "retry accepts only the already-verified deleted target as released and does not delete again");
        Check(effects.Events==std::vector<std::string>{"owner","reference","release"},
            "ambiguous release retry rechecks owner and lease but skips confirmed deletion");
        Check(effects.RuntimeLeaseReferences==std::vector<std::string>{OtherIdentity},
            "idempotent retry leaves all unrelated runtime references intact");

        CleanupState unverified;
        FakeEffects absentOnFirstCheck;
        absentOnFirstCheck.RuntimeLeaseReferences={OtherIdentity};
        Check(Rejects([&]{Complete(unverified,absentOnFirstCheck);}),
            "absence without prior exact reference verification is never treated as released");
    }

    void TestReleaseFailureBeforeCommitCanRetry()
    {
        CleanupState state;
        FakeEffects effects;
        effects.ThrowBeforeReleaseCommit=true;
        Check(Rejects([&]{Complete(state,effects);}),"pre-commit reference failure remains visible");
        Check(state.TargetReferenceVerified&&state.TargetDeleted&&!state.TargetReferenceReleased&&
            effects.RuntimeLeaseReferences==std::vector<std::string>{TargetIdentity,OtherIdentity},
            "pre-commit failure retains the exact target reference");

        Complete(state,effects);
        Check(state.TargetReferenceReleased&&effects.DeleteCalls==1&&
            effects.RuntimeLeaseReferences==std::vector<std::string>{OtherIdentity},
            "retry releases the still-present target reference without repeating deletion");
    }
}

int main()
{
    TestSuccessfulOrderAndIdempotence();
    TestOwnerAndReferenceFailuresRetainState();
    TestOtherOwnersBlockDeletion();
    TestTargetAndLeaseIdentityMismatchesRetainState();
    TestDeleteFailureCanRetry();
    TestPersistedThenThrewReleaseIsIdempotent();
    TestReleaseFailureBeforeCommitCanRetry();
    std::cout<<Checks<<" failed production save cleanup template checks; "<<Failures<<" failed\n";
    return Failures==0?0:1;
}
