// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcnGnsNotificationRecovery.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

using Recovery=NanaBox::HcnGnsNotificationRecovery;
int main(int argc,char** argv)
{
    unsigned tests=0, failures=0;
    auto check=[&](bool ok,char const* name){
        ++tests;if(!ok){++failures;std::cerr<<"FAIL: "<<name<<'\n';}
    };
    Recovery state;
    check(!state.Pending()&&!state.RebindRequired()&&state.ConfirmFullSync(),"healthy path needs no recovery");
    state.Note(Recovery::Overflow); // Actual disconnect callback may be the dropped entry.
    check(state.Pending()&&state.RebindRequired()&&state.Has(Recovery::Overflow),"overflow must revalidate transport");
    check(!state.ConfirmFullSync()&&state.Has(Recovery::Overflow),"cannot clear recovery with an old transport");
    state.Note(Recovery::Overflow);
    state.Note(Recovery::DrainFailure);
    state.Note(Recovery::WrongEpoch);
    check(state.ReasonMask()==(Recovery::Overflow|Recovery::DrainFailure|Recovery::WrongEpoch),
        "repeated loss coalesces and distinct reasons remain visible");
    // No Rebound() call on a failed attempt; owner must retry and skip old inbox.
    check(state.RebindRequired()&&state.Pending(),"failed rebind preserves recovery intent");
    state.Rebound();
    check(!state.RebindRequired()&&state.Pending(),"successful rebind is not full reconciliation");
    // No ConfirmFullSync() on a failed endpoint or port reconciliation.
    check(state.Has(Recovery::DrainFailure),"failed full reconciliation retains poison diagnostic");
    state.Note(Recovery::Disconnect);
    check(state.RebindRequired()&&!state.ConfirmFullSync(),"disconnect during reconciliation restores rebind gate");
    state.Rebound();
    check(state.ConfirmFullSync()&&!state.Pending()&&state.ReasonMask()==0,"only verified full sync clears all reasons");
    state.Note(Recovery::NotificationFailure);
    state.Note(Recovery::MissingTransport);
    check(state.RebindRequired()&&state.Has(Recovery::NotificationFailure)&&state.Has(Recovery::MissingTransport),
        "failed notification and missing transport cannot be silently healthy");

    if(argc!=3)return 2;
    auto read=[](char const* path){
        std::ifstream stream(path);
        std::ostringstream out;
        if(!stream)return std::string{};
        out<<stream.rdbuf();
        return out.str();
    };
    auto worker=read(argv[1]);
    auto relay=read(argv[2]);
    auto guess=[&](char const* text){return worker.find(text);};
    check(guess("GnsNotifications&&!GnsRecovery.RebindRequired()")<guess("GnsNotifications->Drain(RuntimeId,overflow)"),
        "production drain is gated by rebound serial ownership and exact runtime epoch");
    check(guess("notification.RuntimeEpoch!=RuntimeId")<guess("++GnsNotificationCount")&&
          guess("GnsRecovery.Note(Recovery::DrainFailure)")<guess("GnsRecovery.Rebound()"),
        "stale epoch and failure observed before counter/rebind credit");
    check(guess("ReconnectService();\n                        GnsRecovery.Rebound();")!=std::string::npos,
        "production marks rebind after the native call succeeds");
    check(guess("ReconcileAutomaticPorts(Ports)")<guess("GnsRecovery.ConfirmFullSync()")&&
          guess("try { SetState(\"Synchronized\"); }")<guess("GnsRecovery.ConfirmFullSync()"),
        "production confirms recovery after both port reconciliation and synchronized witness");
    check(guess("Type &= ~static_cast<DWORD>(HcnNotificationFlagsReserved);")!=std::string::npos,
        "reserved flags do not mask typed general HNS delete/create notification");
    check(relay.find("WaitForSingleObject(StopEvent.get(),250)")<
            relay.find("WaitForMultipleObjects(2,consumed,FALSE,INFINITE)"),
        "wake failure can retry without waiting on a nonexistent acknowledgement");
    std::cout<<"HCN notification recovery: "<<tests<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
