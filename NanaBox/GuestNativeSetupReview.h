// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <initializer_list>

namespace NanaBox::GuestNativeSetupReview
{
    enum class Outcome
    {
        GuestNotVerified, UnsupportedPlatform, NotAdvertised, StatusNotVerified,
        RuntimeChanged, Unavailable, NotInstalled, Partial, Customized, Disabled,
        Unsettled, DefaultRegistrationShape, DefaultServiceAclRestricted, DefaultServiceAclNonDefault,
        DefaultServiceAclUnverified, ReadyToQuery, ReadyToQueryAcl
    };

    template<class Json>
    Outcome Select(Json const& info)
    {
        if (!info.is_object() || !info.contains("OperatingSystem") || !info.contains("Architecture") ||
            !info.at("OperatingSystem").is_string() || !info.at("Architecture").is_string())
            return Outcome::GuestNotVerified;
        if (info.at("OperatingSystem")!="Windows" || info.at("Architecture")!="AMD64")
            return Outcome::UnsupportedPlatform;
        if (!info.contains("GuestPackage")) return Outcome::NotAdvertised;
        auto const& package=info.at("GuestPackage");
        if (!package.is_object() || !package.contains("Platform") || package.at("Platform")!="windows-x64")
            return Outcome::GuestNotVerified;
        if (!package.contains("NativeSetupStatusVersion")) return Outcome::NotAdvertised;
        auto const& version=package.at("NativeSetupStatusVersion");
        if (!version.is_number_integer() || version!=1) return Outcome::NotAdvertised;
        if (package.contains("NativeSetupStatusMaxVersion"))
        {
            auto const& extended=package.at("NativeSetupStatusMaxVersion");
            if (extended.is_number_integer() && extended==2) return Outcome::ReadyToQueryAcl;
        }
        return Outcome::ReadyToQuery;
    }

    template<class Json>
    Outcome Read(Json const& reply, bool withServiceAcl=false)
    {
        if (!reply.is_object() || reply.size()!=(withServiceAcl?6u:5u) || !reply.contains("Version") ||
            !reply.at("Version").is_number_integer() || reply.at("Version")!=(withServiceAcl?2:1) ||
            !reply.contains("Registration") || !reply.at("Registration").is_string())
            return Outcome::StatusNotVerified;
        for (auto key : {"OwnershipVerified","PayloadVerified","NativeUpdateEnabled"})
            if (!reply.contains(key) || !reply.at(key).is_boolean() || reply.at(key)!=false)
                return Outcome::StatusNotVerified;
        auto defaultShape=Outcome::DefaultRegistrationShape;
        if (withServiceAcl)
        {
            if (!reply.contains("ServiceAclEvidence") || !reply.at("ServiceAclEvidence").is_string())
                return Outcome::StatusNotVerified;
            auto const& acl=reply.at("ServiceAclEvidence");
            if (acl=="RestrictedConfigWriters") defaultShape=Outcome::DefaultServiceAclRestricted;
            else if (acl=="NonDefault") defaultShape=Outcome::DefaultServiceAclNonDefault;
            else if (acl=="Unverified") defaultShape=Outcome::DefaultServiceAclUnverified;
            else return Outcome::StatusNotVerified;
        }
        auto const& state=reply.at("Registration");
        if (state=="Unavailable") return Outcome::Unavailable;
        if (state=="NotInstalled") return Outcome::NotInstalled;
        if (state=="Partial") return Outcome::Partial;
        if (state=="Customized") return Outcome::Customized;
        if (state=="Disabled") return Outcome::Disabled;
        if (state=="Unsettled") return Outcome::Unsettled;
        if (state=="DefaultRegistrationShape") return defaultShape;
        return Outcome::StatusNotVerified;
    }

    // Never reach the second request with a replaced runtime or unverified platform.
    template<class Identity, class Status, class Current>
    Outcome Inspect(Identity identity, Status status, Current current)
    {
        auto phase=Outcome::GuestNotVerified;
        try
        {
            auto info=identity();
            if (!current()) return Outcome::RuntimeChanged;
            auto const selection=Select(info);
            bool const withServiceAcl=selection==Outcome::ReadyToQueryAcl;
            if (!withServiceAcl && selection!=Outcome::ReadyToQuery) return selection;
            phase=Outcome::StatusNotVerified;
            auto reply=status(withServiceAcl);
            if (!current()) return Outcome::RuntimeChanged;
            return Read(reply,withServiceAcl);
        }
        catch (...)
        {
            return phase;
        }
    }
}
