// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestBindLeaseEvidence.h"
#include <cassert>
using namespace NanaBox::GuestBindLeaseEvidence;
using namespace std::chrono_literals;
int main()
{
    constexpr Cookie first=FromDiag(0x11223344u,0x55667788u),second=42,unrelated=99;
    static_assert(first==0x5566778811223344ULL);
    static_assert(FromDiag(0,0)==0);
    static_assert(FromDiag(0xffffffffu,0xffffffffu)==0);
    auto now=std::chrono::steady_clock::time_point{}+100s;
    const Frame wildcard{6,4,0x7d,1};
    const Frame another{6,6,0x7d,1};
    constexpr unsigned port=32001;
    assert(Port(wildcard)==port);
    Pending pending{{{wildcard,first},now+15s},{{wildcard,second},now+15s},{{another,0},now+15s}};
    auto active=Renewals(pending,{},now+14s);
    assert(active.size()==2&&pending.size()==3);  // Two owners share one wire frame.
    active=Renewals(pending,{{6,port,first},{6,port,unrelated},{17,port,second},{6,port+1,second}},now+15s);
    assert(active.size()==1&&active.count(wildcard)==1);
    assert(pending.size()==1&&pending.begin()->first.second==first);
    // If the kernel still reports the exact socket and port, local address
    // selection, address family spelling and bound/connected states do not matter.
    active=Renewals(pending,{{6,port,first}},now+30s);
    assert(active.size()==1&&pending.size()==1);
    active=Renewals(pending,{{6,port,unrelated}},now+31s);
    assert(active.empty()&&pending.empty());
    pending[{wildcard,0}]=now+15s;
    assert(Renewals(pending,{{6,port,0}},now+16s).empty()&&pending.empty());
}
