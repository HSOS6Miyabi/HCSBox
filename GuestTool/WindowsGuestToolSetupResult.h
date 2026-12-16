// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolRegistrationModel.h"
#include <string>
#include <string_view>

namespace NanaBox::GuestToolSetup
{
    inline constexpr wchar_t InstallConfirmation[] =
        L"Install HCSBox Guest Tool on this Windows guest?\n\n"
        L"Setup installs and starts the Guest Tool and Guest Network services with default permissions.\n\n"
        L"For optional features, see the media README for manual setup.";

    inline constexpr wchar_t UpdateConfirmation[] =
        L"Update the existing HCSBox Guest Tool on this Windows guest?\n\n"
        L"Setup replaces the Guest Tool files and preserves the existing service settings and running state.\n\n"
        L"For legacy or customized installations, see the media README for manual setup.";

    constexpr wchar_t const* SetupReviewRefusal(std::string_view state) noexcept
    {
        if (state=="Partial") return L"Only one Guest Tool service is registered. See the media README to inspect or repair this partial installation. Nothing was changed.";
        if (state=="Customized") return L"Guest Tool has customized service settings. See the media README for manual setup. Nothing was changed.";
        if (state=="Unsettled") return L"A Guest Tool service is changing state. Wait for it to settle before reopening setup. Nothing was changed.";
        return L"Setup could not read the Guest Tool service registrations. Check Services before reopening setup. Nothing was changed.";
    }


    enum class SetupMode { Interactive, Quiet, Invalid };
    constexpr SetupMode ParseSetupMode(std::wstring_view commandLine) noexcept
    {
        const auto first = commandLine.find_first_not_of(L" \t");
        if (first == std::wstring_view::npos) return SetupMode::Interactive;
        const auto last = commandLine.find_last_not_of(L" \t");
        return commandLine.substr(first, last - first + 1) == L"--quiet"
            ? SetupMode::Quiet : SetupMode::Invalid;
    }

    // A committed transaction with unreadable service state is not a failure.
    constexpr int CommittedServiceStatusUnconfirmed = 2;
    constexpr int CompletionExitCode(SetupMode mode, bool warning) noexcept
    {
        return mode == SetupMode::Quiet && warning ? CommittedServiceStatusUnconfirmed : 0;
    }

    enum class ServiceState { Running, Stopped, Transitioning, Unavailable };
    constexpr wchar_t const* StateLabel(ServiceState state) noexcept
    {
        switch(state)
        {
        case ServiceState::Running: return L"running";
        case ServiceState::Stopped: return L"stopped";
        case ServiceState::Transitioning: return L"not yet stable";
        default: return L"could not be verified";
        }
    }
    struct ExpectedServiceState { bool CoreRunning=true, NetworkRunning=true; };
    struct Result { std::wstring Text; bool Warning; };
    template<class ReadState>
    Result ReadCompletion(bool updated,ExpectedServiceState expected,ReadState read)
    {
        const auto core=read(false);
        const auto network=read(true);
        const bool unavailable=core==ServiceState::Unavailable||network==ServiceState::Unavailable;
        const bool transitioning=core==ServiceState::Transitioning||network==ServiceState::Transitioning;
        const bool notRunning=core!=ServiceState::Running||network!=ServiceState::Running;
        const bool needsAttention=unavailable||transitioning||
            ((core==ServiceState::Running)!=expected.CoreRunning)||
            ((network==ServiceState::Running)!=expected.NetworkRunning);
        std::wstring text=updated?L"HCSBox Guest Tool files were updated. Existing service settings were preserved."
                                 :L"HCSBox Guest Tool was installed.";
        text+=L"\n\nGuest Tool service: ";
        text+=StateLabel(core);
        text+=L"\nGuest Network service: ";
        text+=StateLabel(network);
        if(needsAttention)
            text+=L"\n\nSetup completed, but service readiness is not confirmed. Check these services in Services before retrying setup.";
        else if(updated&&notRunning)
            text+=L"\n\nUpdates preserve the prior running state. If a service should be running now, check it in Services.";
        return {text,needsAttention};
    }
}
