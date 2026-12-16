// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string>
#include <string_view>

namespace NanaBox::GuestToolSetup
{
    inline constexpr wchar_t SetupConfirmation[] =
        L"Install or update HCSBox Guest Tool on this Windows guest?\n\n"
        L"Initial setup installs and starts the Guest Tool and Guest Network services with default permissions. "
        L"Updates preserve the existing service settings and running state.\n\n"
        L"For legacy or customized installations and optional features, see the media README for manual setup.";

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
    struct Result { std::wstring Text; bool Warning; };
    template<class ReadState>
    Result ReadCompletion(bool updated,ReadState read)
    {
        const auto core=read(false);
        const auto network=read(true);
        const bool unavailable=core==ServiceState::Unavailable||network==ServiceState::Unavailable;
        const bool transitioning=core==ServiceState::Transitioning||network==ServiceState::Transitioning;
        const bool notRunning=core!=ServiceState::Running||network!=ServiceState::Running;
        const bool needsAttention=unavailable||transitioning||(!updated&&notRunning);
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
