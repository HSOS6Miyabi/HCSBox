// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <initializer_list>

namespace NanaBox::GuestNativeSetupReview
{
    enum class Outcome
    {
        GuestNotVerified, UnsupportedPlatform, NotAdvertised, StatusNotVerified,
        RuntimeChanged, Unavailable, NotInstalled, Partial, Customized, Disabled,
        Unsettled, DefaultRegistrationShape, ReadyToQuery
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
        return version.is_number_integer() && version==1 ? Outcome::ReadyToQuery : Outcome::NotAdvertised;
    }

    template<class Json>
    Outcome Read(Json const& reply)
    {
        if (!reply.is_object() || reply.size()!=5 || !reply.contains("Version") ||
            !reply.at("Version").is_number_integer() || reply.at("Version")!=1 ||
            !reply.contains("Registration") || !reply.at("Registration").is_string())
            return Outcome::StatusNotVerified;
        for (auto key : {"OwnershipVerified","PayloadVerified","NativeUpdateEnabled"})
            if (!reply.contains(key) || !reply.at(key).is_boolean() || reply.at(key)!=false)
                return Outcome::StatusNotVerified;
        auto const& state=reply.at("Registration");
        if (state=="Unavailable") return Outcome::Unavailable;
        if (state=="NotInstalled") return Outcome::NotInstalled;
        if (state=="Partial") return Outcome::Partial;
        if (state=="Customized") return Outcome::Customized;
        if (state=="Disabled") return Outcome::Disabled;
        if (state=="Unsettled") return Outcome::Unsettled;
        if (state=="DefaultRegistrationShape") return Outcome::DefaultRegistrationShape;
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
            if (selection!=Outcome::ReadyToQuery) return selection;
            phase=Outcome::StatusNotVerified;
            auto reply=status();
            if (!current()) return Outcome::RuntimeChanged;
            return Read(reply);
        }
        catch (...)
        {
            return phase;
        }
    }
}
