// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolSetupUpgrade.h"
#include <cassert>
#include <stdexcept>

using NanaBox::GuestToolSetup::UpgradeOwnedPair;
int main()
{
    for(bool stopped:{false,true})
    {
        unsigned calls=0;
        auto removed=NanaBox::GuestToolSetup::RemoveCreatedServiceAfterStop(
            [&]{assert(calls++==0);},[&]{assert(calls++==1);return stopped;},
            [&]{assert(calls++==2);return true;});
        assert(removed==stopped&&calls==(stopped?3u:2u));
    }
    assert(!NanaBox::GuestToolSetup::RemoveCreatedServiceAfterStop([]{},[]{return true;},[]{return false;}));
    using NanaBox::GuestToolSetup::SameFileIdentity;
    static_assert(SameFileIdentity({1,2,3},{1,2,3}));
    static_assert(!SameFileIdentity({1,2,3},{2,2,3}));
    static_assert(!SameFileIdentity({1,2,3},{1,2,4}));
    static_assert(!SameFileIdentity({1,2,3},{1,3,3}));
    for(unsigned scenario=0;scenario<5;++scenario)
    {
        std::array<bool,2> running{false,true};
        std::array<int,2> files{1,1};
        std::array<bool,2> replaced{};
        bool rollbackFailed=false,failed=false;
        bool firstStart=true;
        try
        {
            UpgradeOwnedPair(std::array<bool,2>{false,true},
                [&](unsigned i){
                    if(scenario==4&&i==1&&!firstStart)throw std::runtime_error("rollback stop refused");
                    if(scenario==3&&i==1&&firstStart)throw std::runtime_error("stop refused");
                    running[i]=false;
                },
                [&](unsigned i){
                    replaced[i]=true;files[i]=2;
                    if(scenario==1&&i==1)throw std::runtime_error("replace failed after mutation");
                },
                [&](unsigned i){if(replaced[i])files[i]=1;},
                [&](unsigned i){
                    if(i==1&&firstStart&&(scenario==2||scenario==4))
                    {firstStart=false;throw std::runtime_error("new core startup failed");}
                    running[i]=true;
                },[&]{rollbackFailed=true;});
        }
        catch(std::runtime_error const&){failed=true;}
        assert(failed==(scenario!=0));
        assert(rollbackFailed==(scenario==4));
        assert(!running[0]);
        if(!rollbackFailed)
        {
            assert(running[1]);
            assert(files[0]==(scenario==0?2:1)&&files[1]==(scenario==0?2:1));
        }
    }
}
