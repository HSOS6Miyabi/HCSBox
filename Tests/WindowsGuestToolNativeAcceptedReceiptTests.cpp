// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeAcceptedReceipt.h"
#include <cassert>
using namespace NanaBox::GuestToolOwnedUpdate;
using namespace NanaBox::GuestToolOwnedUpdate::Lifecycle;
using namespace std::chrono;
int main()
{
    const auto now=AcceptedReceiptGate::Clock::time_point{}+seconds(75);
    StageOperation op{};op.OwnerPid=42;op.OwnerCreationTime=64;op.Operation[0]=1;op.ManifestHash[0]=2;
    StageDigest challenge{},session{};
    challenge[0]=3;session[1]=4;
    for(unsigned scenario=0;scenario<10;++scenario)
    {
        auto enrolled=AcceptedPeer{session,scenario!=7};
        AcceptedReceiptGate gate(op,challenge,enrolled,now);
        auto peer=AcceptedPeer{session,scenario!=5};
        auto receipt=AcceptedReceipt{op,challenge};
        if(scenario==2)++peer.Connection[1];
        if(scenario==3)++receipt.Challenge[0];
        if(scenario==4)++receipt.Operation.ManifestHash[0];
        if(scenario==8)++receipt.Operation.OwnerPid;
        if(scenario==9)++receipt.Operation.Operation[0];
        const auto first=gate.ConsumeExplicitFrame(scenario==1?nullptr:&receipt,peer,
            now+(scenario==6?seconds(10):seconds(9)));
        auto const expected=scenario==0?Ack::AuthenticatedAccepted:
            (scenario==1||scenario==6)?Ack::MissingOrUncertain:Ack::Rejected;
        assert(first==expected);
        assert(gate.ConsumeExplicitFrame(&receipt,{session,true},now)==Ack::Rejected);
    }
}
