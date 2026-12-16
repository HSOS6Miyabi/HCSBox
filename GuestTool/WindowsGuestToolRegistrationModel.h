// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::GuestToolSetup
{
    enum class SetupIntent { Automatic, Install, Update, Refuse };

    constexpr SetupIntent ReviewRegistration(std::string_view registration) noexcept
    {
        if (registration=="NotInstalled") return SetupIntent::Install;
        // A deliberately disabled service is still an existing installation:
        // the update preserves startup policy and does not start it.
        if (registration=="DefaultRegistrationShape" || registration=="Disabled") return SetupIntent::Update;
        return SetupIntent::Refuse;
    }

    constexpr bool ApprovedPair(SetupIntent intent, bool bothPresent) noexcept
    {
        return intent==SetupIntent::Automatic || (bothPresent ? intent==SetupIntent::Update : intent==SetupIntent::Install);
    }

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

    enum class ServiceAcl { Unverified, NonDefault, RestrictedConfigWriters };
    enum class AceKind { Allow, Deny, Other };

    constexpr ServiceAcl BeginServiceAcl(bool trustedOwner, bool explicitDacl) noexcept
    {
        return trustedOwner && explicitDacl ? ServiceAcl::RestrictedConfigWriters : ServiceAcl::NonDefault;
    }

    constexpr ServiceAcl ObserveServiceAce(ServiceAcl prior, AceKind kind,
        bool trusteeTrusted, bool grantsConfigWrite) noexcept
    {
        if (prior==ServiceAcl::NonDefault) return prior;
        if (kind==AceKind::Allow && !trusteeTrusted && grantsConfigWrite) return ServiceAcl::NonDefault;
        if (kind==AceKind::Other) return ServiceAcl::Unverified;
        return prior;
    }

    constexpr ServiceAcl PairServiceAcl(ServiceAcl core, ServiceAcl network) noexcept
    {
        if (core==ServiceAcl::NonDefault || network==ServiceAcl::NonDefault) return ServiceAcl::NonDefault;
        return core==network ? core : ServiceAcl::Unverified;
    }

    template<class Json>
    Json RegistrationReadback(char const* pairedRegistration, bool withServiceAcl=false,
        ServiceAcl acl=ServiceAcl::Unverified)
    {
        Json reply={{"Version",withServiceAcl?2:1},{"Registration",pairedRegistration},
            {"OwnershipVerified",false},{"PayloadVerified",false},{"NativeUpdateEnabled",false}};
        if (withServiceAcl) reply["ServiceAclEvidence"]=acl==ServiceAcl::RestrictedConfigWriters
            ? "RestrictedConfigWriters" : acl==ServiceAcl::NonDefault ? "NonDefault" : "Unverified";
        return reply;
    }
}
