// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeStage.h"

namespace NanaBox::GuestToolOwnedUpdate::Lifecycle
{
    inline bool SameOperation(StageOperation const& a,StageOperation const& b) noexcept
    {
        return a.OwnerPid&&a.OwnerCreationTime&&a.Operation!=StageDigest{}&&a.ManifestHash!=StageDigest{}&&
            a.OwnerPid==b.OwnerPid&&a.OwnerCreationTime==b.OwnerCreationTime&&
            a.Operation==b.Operation&&a.ManifestHash==b.ManifestHash;
    }

    enum class Ack { MissingOrUncertain, Rejected, AuthenticatedAccepted };
    enum class Outcome { Applied, PriorRestored, Unused, RecoveryUnconfirmed };
    enum class State { AwaitingAcceptance, ExitRequested, Abandoned, OwnerStopped,
        PackageUnused, RecoveryRequired, RestartedAfterApply, RestartedAfterRollback };

    // This state belongs to one protected offer (never a persistent bearer
    // ticket). Delivery of bytes is not evidence that the peer accepted them.
    class Handoff
    {
        StageOperation Bound;
        State Current=State::AwaitingAcceptance;
    public:
        explicit Handoff(StageOperation bound):Bound(bound){}
        Handoff(Handoff const&)=delete;
        Handoff& operator=(Handoff const&)=delete;
        State GetState()const noexcept{return Current;}

        // ownerStillMatches must re-read Running and PID from SCM and use the
        // original process object/creation time. No remotely supplied bit.
        template<class Ready,class OwnerStillMatches,class ScheduleGracefulExit,class ReleasePermit>
        bool RequestExit(StageOperation const& received,Ack acknowledgement,Ready ready,
            OwnerStillMatches ownerStillMatches,ScheduleGracefulExit scheduleGracefulExit,ReleasePermit releasePermit)
        {
            if(Current!=State::AwaitingAcceptance)return false;
            Current=State::Abandoned; // a lost/mismatched response cannot be retried
            if(acknowledgement!=Ack::AuthenticatedAccepted||!SameOperation(Bound,received)||
               !ready()||!ownerStillMatches(Bound))return false;
            // From this point the service may already be exiting. Never
            // report a harmless abort or release a second permit on failure.
            Current=State::RecoveryRequired;
            if(!scheduleGracefulExit())return false;
            if(!releasePermit())return false;
            Current=State::ExitRequested;
            return true;
        }
    };

    // Worker-local continuation. Only the private one-use permit and exact
    // stopped evidence can create authority to restart a formerly running core.
    class WorkerRestart
    {
        StageOperation Bound;
        State Current=State::Abandoned;
    public:
        explicit WorkerRestart(StageOperation bound):Bound(bound){}
        WorkerRestart(WorkerRestart const&)=delete;
        WorkerRestart& operator=(WorkerRestart const&)=delete;
        State GetState()const noexcept{return Current;}

        template<class SpendPermit,class AwaitExactStopped>
        bool Admit(StageOperation const& receipt,SpendPermit spendPermit,AwaitExactStopped awaitExactStopped)
        {
            if(Current!=State::Abandoned)return false;
            Current=State::PackageUnused;
            if(!SameOperation(Bound,receipt)||!spendPermit())return false;
            Current=State::RecoveryRequired;
            if(!awaitExactStopped(Bound))return false;
            Current=State::OwnerStopped;
            return true;
        }

        template<class ExactStopped,class RestartOnce>
        bool Finish(Outcome outcome,ExactStopped exactStopped,RestartOnce restartOnce)
        {
            if(Current!=State::OwnerStopped)return false;
            if(outcome==Outcome::Unused){Current=State::PackageUnused;return false;}
            Current=State::RecoveryRequired; // spend restart before making calls
            if((outcome!=Outcome::Applied&&outcome!=Outcome::PriorRestored)||
               !exactStopped(Bound)||!restartOnce())return false;
            Current=outcome==Outcome::Applied?State::RestartedAfterApply:State::RestartedAfterRollback;
            return true;
        }
    };
}
