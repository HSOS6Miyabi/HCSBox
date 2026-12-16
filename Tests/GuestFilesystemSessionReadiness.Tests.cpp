// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestFilesystemSessionReadiness.h"
#include <cassert>
#include <string_view>
using namespace std::literals;
using namespace NanaBox::GuestFilesystemSessionReadiness;

struct State
{
    bool InstancePresent,Initialized,Completed;
    char const* Phase() const noexcept
    {return !InstancePresent?"NotRunning":Completed?"Completed":Initialized?"Initialized":"Starting";}
};
int main()
{
    constexpr State absent{false,false,false},starting{true,false,false},initialized{true,true,false},completed{true,true,true};
    auto check=[](State before,State after,bool verify,bool published,std::string_view expected,unsigned queries,unsigned probes)
    {
        unsigned seen=0,checked=0;
        auto result=Observe([&]{return seen++==0?before:after;},[&]{++checked;return published;},verify);
        assert(result==expected&&seen==queries&&checked==probes);
    };
    check(absent,absent,true,true,"NotRunning",1,0);
    check(starting,initialized,true,true,"Starting",1,0);
    check(completed,initialized,true,true,"Completed",1,0);
    check(initialized,initialized,false,true,"Initialized",1,0);
    check(initialized,initialized,true,false,"Initialized",1,1);
    check(initialized,completed,true,true,"Completed",2,1);
    check(initialized,absent,true,true,"NotRunning",2,1);
    check(initialized,starting,true,true,"Starting",2,1);
    check(initialized,initialized,true,true,"Ready",2,1);
    assert(!CanOpen(true,true)&&!CanOpen(false,false)&&CanOpen(false,true));
}
