// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeLifecycle.h"
#include <cassert>
#include <string>
using namespace NanaBox::GuestToolOwnedUpdate;
using namespace NanaBox::GuestToolOwnedUpdate::Lifecycle;

int main()
{
    StageOperation bound{};
    bound.Operation[0]=1;bound.ManifestHash[1]=2;bound.OwnerPid=42;bound.OwnerCreationTime=900;
    for(unsigned scenario=0;scenario<9;++scenario)
    {
        auto received=bound;
        if(scenario==2)++received.Operation[0];
        if(scenario==3)++received.OwnerCreationTime;
        if(scenario==8)++received.ManifestHash[0];
        const auto ack=scenario==1?Ack::MissingOrUncertain:Ack::AuthenticatedAccepted;
        Handoff owner(bound);
        std::string events;
        auto ready=[&]{events+='R';return scenario!=7;};
        auto check=[&](auto const& identity){assert(SameOperation(identity,bound));events+='C';return scenario!=4;};
        auto exit=[&]{events+='E';return scenario!=5;};
        auto permit=[&]{events+='P';return scenario!=6;};
        const auto accepted=owner.RequestExit(received,ack,ready,check,exit,permit);
        assert(accepted==(scenario==0));
        const char* expected[]{"RCEP","","","","RC","RCE","RCEP","R",""};
        assert(events==expected[scenario]);
        const auto finalState=scenario==0?State::ExitRequested:
            (scenario==5||scenario==6)?State::RecoveryRequired:State::Abandoned;
        assert(owner.GetState()==finalState);
        assert(!owner.RequestExit(bound,Ack::AuthenticatedAccepted,ready,check,exit,permit));
        assert(events==expected[scenario]);
    }

    for(unsigned scenario=0;scenario<10;++scenario)
    {
        auto received=bound;
        if(scenario==2)++received.OwnerPid;
        WorkerRestart worker(bound);
        unsigned permits=0,stoppedChecks=0,starts=0;
        auto ticket=[&]{++permits;return scenario!=3;};
        auto wait=[&](auto const& op){assert(SameOperation(op,bound));++stoppedChecks;return scenario!=4;};
        const auto admitted=worker.Admit(received,ticket,wait);
        assert(admitted==(scenario!=2&&scenario!=3&&scenario!=4));
        assert(permits==(scenario==2?0u:1u));
        assert(stoppedChecks==((scenario==2||scenario==3)?0u:1u));
        assert(!worker.Admit(bound,ticket,wait));
        auto restart=[&]{++starts;return scenario!=7;};
        auto verify=[&](auto const& op){assert(SameOperation(op,bound));++stoppedChecks;return scenario!=8;};
        auto outcome=scenario==1?Outcome::PriorRestored:scenario==5?Outcome::Unused:
            scenario==6?Outcome::RecoveryUnconfirmed:Outcome::Applied;
        auto restarted=worker.Finish(outcome,verify,restart);
        const bool success=scenario==0||scenario==1||scenario==9;
        assert(restarted==success);
        assert(starts==(success||scenario==7?1u:0u));
        if(scenario==1)assert(worker.GetState()==State::RestartedAfterRollback);
        else if(success)assert(worker.GetState()==State::RestartedAfterApply);
        else if(scenario==2||scenario==3||scenario==5)assert(worker.GetState()==State::PackageUnused);
        else assert(worker.GetState()==State::RecoveryRequired);
        assert(!worker.Finish(Outcome::Applied,verify,restart));
        assert(starts==(success||scenario==7?1u:0u));
    }

    Handoff uncertain(bound);
    try
    {
        (void)uncertain.RequestExit(bound,Ack::AuthenticatedAccepted,[]{return true;},
            [](auto const&){return true;},[]()->bool{throw std::runtime_error("uncertain scheduling");},
            []{assert(false);return false;});
        assert(false);
    }
    catch(std::runtime_error const&){assert(uncertain.GetState()==State::RecoveryRequired);}
}
