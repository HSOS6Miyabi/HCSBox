// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestCheckpointThawReceipt.h"
#include <cassert>
using NanaBox::GuestCheckpoint::ThawReceipt;
using namespace std::chrono;
int main()
{
    ThawReceipt receipt;
    const auto now=ThawReceipt::Clock::time_point{}+seconds(100);
    assert(!receipt.Replay("token","epoch","nonce",false,now));
    receipt.Remember("token","epoch","nonce",false,now);
    assert(receipt.Replay("token","epoch","nonce",false,now)==false);
    assert(!receipt.Replay("other","epoch","nonce",false,now));
    assert(!receipt.Replay("token","other","nonce",false,now));
    assert(!receipt.Replay("token","epoch","other",false,now));
    assert(!receipt.Replay("token","epoch","nonce",true,now));
    assert(receipt.Replay("token","epoch","nonce",false,now+seconds(89))==false);
    assert(!receipt.Replay("token","epoch","nonce",false,now+seconds(90)));
    receipt.Remember("token","epoch","nonce",true,now+seconds(100));
    assert(receipt.Replay("token","epoch","nonce",false,now+seconds(101))==true);
    receipt.Clear();
    assert(!receipt.Replay("token","epoch","nonce",false,now+seconds(102)));
    receipt.Remember("new","epoch","nonce",false,now+seconds(103));
    assert(!receipt.Replay("token","epoch","nonce",false,now+seconds(104)));
    assert(receipt.Replay("new","epoch","nonce",false,now+seconds(104))==false);
    receipt.Prune(now+seconds(194));
    assert(!receipt.Replay("new","epoch","nonce",false,now+seconds(195)));


    // Reading an existing receipt needs no token and does not extend the
    // observation window or synthesize a successful thaw for another lease.
    const std::string witnessNonce(64,'a');
    const std::string oldEpoch="9feee0a5-6d12-4b84-88bd-54be1a6d3d46";
    const std::string newEpoch="83c965e1-8484-481a-8bfd-c256ef1b4c74";
    assert(!receipt.Observed(oldEpoch,witnessNonce,false,now));
    receipt.Remember("secret",std::string(oldEpoch),std::string(witnessNonce),true,now);
    assert(receipt.Observed(oldEpoch,witnessNonce,false,now));
    assert(!receipt.Observed(newEpoch,witnessNonce,false,now));
    assert(!receipt.Observed(oldEpoch,std::string(64,'b'),false,now));
    assert(!receipt.Observed(oldEpoch,witnessNonce,true,now));
    assert(!receipt.Replay(witnessNonce,oldEpoch,witnessNonce,false,now));
    assert(receipt.Observed(oldEpoch,witnessNonce,false,now+seconds(89)));
    assert(!receipt.Observed(oldEpoch,witnessNonce,false,now+seconds(90)));
    assert(!receipt.Replay("secret",oldEpoch,witnessNonce,false,now+seconds(90)));
    receipt.Remember("new",std::string(oldEpoch),std::string(witnessNonce),false,now);
    receipt.Clear();
    assert(!receipt.Observed(oldEpoch,witnessNonce,false,now));


}
