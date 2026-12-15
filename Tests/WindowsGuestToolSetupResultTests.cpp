// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolSetupResult.h"
#include <cassert>
int main()
{
    using namespace NanaBox::GuestToolSetup;
    using S=ServiceState;
    auto check=[](bool updated,S core,S network,bool warn)
    {
        unsigned queries=0;
        const auto result=ReadCompletion(updated,[&](bool net)
        {
            assert(net==(queries==1));
            ++queries;
            return net?network:core;
        });
        assert(queries==2&&result.Warning==warn);
        return result.Text;
    };
    auto fresh=check(false,S::Running,S::Running,false);
    assert(fresh.find(L"installed")!=std::wstring::npos&&fresh.find(L"service: running")!=std::wstring::npos);
    auto degraded=check(false,S::Running,S::Stopped,true);
    assert(degraded.find(L"Guest Network service: stopped")!=std::wstring::npos);
    auto upgrade=check(true,S::Stopped,S::Running,false);
    assert(upgrade.find(L"files were updated")!=std::wstring::npos&&upgrade.find(L"Guest Tool service: stopped")!=std::wstring::npos);
    auto uncertain=check(true,S::Unavailable,S::Transitioning,true);
    assert(uncertain.find(L"could not be verified")!=std::wstring::npos&&
        uncertain.find(L"not yet stable")!=std::wstring::npos&&uncertain.find(L"reboot")==std::wstring::npos);
    check(true,S::Stopped,S::Stopped,false);
    check(false,S::Transitioning,S::Running,true);
}
