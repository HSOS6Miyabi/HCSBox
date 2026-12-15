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
}
