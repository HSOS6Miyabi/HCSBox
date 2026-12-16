// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestFilesystemReadyWitness.h"
#include <cassert>
#include <optional>
#include <stdexcept>
#include <vector>

using namespace NanaBox::GuestFilesystemReadyWitness;

struct Binding
{
    unsigned approval,epoch;
    bool readonly;
    bool operator==(Binding const& other)const
    {return approval==other.approval&&epoch==other.epoch&&readonly==other.readonly;}
};
struct Snapshot {unsigned servicePid,serviceStart,installation;std::optional<Binding> first,second;};
int main()
{
    Binding const a{17,22,true},b{31,44,false};
    Snapshot stable{5,100,9,a,b};
    auto verify=[&](Snapshot fresh,bool sameMapping=true,bool suppressed=false,bool ready=true)
    {
        std::vector<Binding> rows;
        if(ready)rows={a,b};
        unsigned confirmations=0;
        auto result=Revalidate(rows,[&]{++confirmations;return fresh;},[&](auto const& current,auto const& expected)
        {
            return current.servicePid==stable.servicePid&&current.serviceStart==stable.serviceStart&&
                current.installation==stable.installation&&
                Matches(expected[0],current.first?&*current.first:nullptr,sameMapping,suppressed)&&
                Matches(expected[1],current.second?&*current.second:nullptr,true,false);
        });
        assert(confirmations==static_cast<unsigned>(ready));
        return result;
    };
    assert(verify(stable));
    assert(!verify({5,100,9,a,std::nullopt})); // approval revoked from one Ready row
    assert(!verify({5,100,9,a,Binding{32,44,false}})); // approval revised
    assert(!verify({5,100,9,a,Binding{31,45,false}})); // runtime replaced
    assert(!verify({5,100,9,a,Binding{31,44,true}})); // rights changed
    assert(!verify({5,101,9,a,b})); // same service PID reused
    assert(!verify({5,100,10,a,b})); // installation replaced
    assert(!verify(stable,false));
    assert(!verify(stable,true,true));
    assert(verify({},false,true,false)); // no extra browse without Ready evidence
    bool threw=false;
    try
    {
        (void)Revalidate(std::vector<Binding>{a},[]()->Snapshot{throw std::runtime_error("authenticated browse failed");},
            [](auto const&,auto const&){return true;});
    }
    catch(std::runtime_error const&){threw=true;}
    assert(threw);
}
