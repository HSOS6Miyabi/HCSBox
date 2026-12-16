// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolSetupResult.h"
#include <cassert>
#include <stdexcept>
int main()
{
    using namespace NanaBox::GuestToolSetup;
    using S=ServiceState;
    constexpr std::wstring_view install{InstallConfirmation}, update{UpdateConfirmation};
    static_assert(install.find(L"installs and starts the Guest Tool and Guest Network services") != install.npos);
    static_assert(update.find(L"preserves the existing service settings and running state") != update.npos);
    static_assert(install.find(L"media README") != install.npos && update.find(L"media README") != update.npos);
    static_assert(ReviewRegistration("NotInstalled")==SetupIntent::Install);
    static_assert(ReviewRegistration("DefaultRegistrationShape")==SetupIntent::Update);
    static_assert(ReviewRegistration("Disabled")==SetupIntent::Update);
    static_assert(ReviewRegistration("Partial")==SetupIntent::Refuse);
    static_assert(ReviewRegistration("Customized")==SetupIntent::Refuse);
    static_assert(ReviewRegistration("Unsettled")==SetupIntent::Refuse);
    static_assert(ReviewRegistration("Unavailable")==SetupIntent::Refuse);
    static_assert(ReviewRegistration("unknown")==SetupIntent::Refuse);
    static_assert(ApprovedPair(SetupIntent::Install,false) && !ApprovedPair(SetupIntent::Install,true));
    static_assert(ApprovedPair(SetupIntent::Update,true) && !ApprovedPair(SetupIntent::Update,false));
    static_assert(ApprovedPair(SetupIntent::Automatic,true) && ApprovedPair(SetupIntent::Automatic,false));
    static_assert(!ApprovedPair(SetupIntent::Refuse,true) && !ApprovedPair(SetupIntent::Refuse,false));
    static_assert(ParseSetupMode(L"") == SetupMode::Interactive);
    static_assert(ParseSetupMode(L" \t") == SetupMode::Interactive);
    static_assert(ParseSetupMode(L"--quiet") == SetupMode::Quiet);
    static_assert(ParseSetupMode(L" \t--quiet\t ") == SetupMode::Quiet);
    static_assert(ParseSetupMode(L"--quiet --extra") == SetupMode::Invalid);
    static_assert(ParseSetupMode(L"--quiet --quiet") == SetupMode::Invalid);
    static_assert(ParseSetupMode(L"--QUIET") == SetupMode::Invalid);
    static_assert(ParseSetupMode(L"\"--quiet\"") == SetupMode::Invalid);
    static_assert(ParseSetupMode(L"/quiet") == SetupMode::Invalid);
    static_assert(CompletionExitCode(SetupMode::Interactive, true) == 0);
    static_assert(CompletionExitCode(SetupMode::Quiet, false) == 0);
    static_assert(CompletionExitCode(SetupMode::Quiet, true) == 2);
    auto check=[](bool updated,S core,S network,bool warn,ExpectedServiceState expected={})
    {
        unsigned queries=0;
        const auto result=ReadCompletion(updated,expected,[&](bool net)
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
    auto upgrade=check(true,S::Stopped,S::Running,false,{false,true});
    assert(upgrade.find(L"files were updated")!=std::wstring::npos&&upgrade.find(L"Guest Tool service: stopped")!=std::wstring::npos);
    auto uncertain=check(true,S::Unavailable,S::Transitioning,true);
    assert(uncertain.find(L"could not be verified")!=std::wstring::npos&&
        uncertain.find(L"not yet stable")!=std::wstring::npos&&uncertain.find(L"reboot")==std::wstring::npos);
    check(true,S::Stopped,S::Stopped,false,{false,false});
    check(true,S::Stopped,S::Running,true,{true,true});
    check(true,S::Running,S::Stopped,true,{true,true});
    check(true,S::Running,S::Running,true,{false,true});
    check(false,S::Transitioning,S::Running,true);
    try
    {
        (void)ReadCompletion(true,{},[](bool)->S {throw std::runtime_error("readback failed");});
        assert(false);
    }
    catch(std::runtime_error const&){}
}
