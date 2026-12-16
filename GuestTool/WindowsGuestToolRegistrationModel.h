// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::GuestToolSetup
{
    enum class Registration { Missing, Unavailable, NonDefault, Disabled, Settling, DefaultShape };

    inline constexpr bool ExactDefaultRegistration(std::wstring_view command, std::wstring_view account,
        bool ownProcess, bool dependencies, std::wstring_view expected) noexcept
    {
        constexpr std::wstring_view system=L"localsystem";
        if (!ownProcess || dependencies || expected.empty() || command!=expected || account.size()!=system.size())
            return false;
        for (std::size_t i=0;i<system.size();++i)
        {
            auto ch=account[i];
            if (ch>=L'A' && ch<=L'Z') ch=static_cast<wchar_t>(ch+L'a'-L'A');
            if (ch!=system[i]) return false;
        }
        return true;
    }

    inline constexpr Registration InspectRegistration(bool exact, bool disabled, bool settled) noexcept
    {
        return !exact ? Registration::NonDefault : disabled ? Registration::Disabled :
            !settled ? Registration::Settling : Registration::DefaultShape;
    }

    inline constexpr char const* PairCompatibility(Registration core, Registration network) noexcept
    {
        if (core==Registration::Unavailable || network==Registration::Unavailable) return "Unavailable";
        if (core==Registration::Missing && network==Registration::Missing) return "NotInstalled";
        if (core==Registration::Missing || network==Registration::Missing) return "Partial";
        if (core==Registration::NonDefault || network==Registration::NonDefault) return "Customized";
        if (core==Registration::Disabled || network==Registration::Disabled) return "Disabled";
        if (core==Registration::Settling || network==Registration::Settling) return "Unsettled";
        return "DefaultRegistrationShape";
    }

    template<class Json>
    Json RegistrationReadback(char const* pairedRegistration)
    {
        return {{"Version",1},{"Registration",pairedRegistration},
            {"OwnershipVerified",false},{"PayloadVerified",false},{"NativeUpdateEnabled",false}};
    }
}
