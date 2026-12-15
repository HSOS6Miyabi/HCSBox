// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace NanaBox::NativeScsiInventory
{
    enum class Evidence { ConfiguredOnly, RuntimeAcknowledged, TransitionUnverified, NotApplicable };
    enum class Kind { VirtualDisk, Dvd, PhysicalDisk, Unknown };
    enum class Origin { Configured, GuestTools };

    constexpr const char* EvidenceName(Evidence value) noexcept
    {
        switch (value)
        {
        case Evidence::ConfiguredOnly: return "ConfiguredOnly";
        case Evidence::RuntimeAcknowledged: return "RuntimeAcknowledged";
        case Evidence::TransitionUnverified: return "TransitionUnverified";
        case Evidence::NotApplicable: return "NotApplicable";
        }
        return "TransitionUnverified";
    }

    constexpr Evidence SelectEvidence(bool utilityVm, bool running, bool transition) noexcept
    {
        if (utilityVm) return Evidence::NotApplicable;
        if (transition) return Evidence::TransitionUnverified;
        return running ? Evidence::RuntimeAcknowledged : Evidence::ConfiguredOnly;
    }

    constexpr const char* KindName(Kind value) noexcept
    {
        switch (value)
        {
        case Kind::VirtualDisk: return "VirtualDisk";
        case Kind::Dvd: return "Dvd";
        case Kind::PhysicalDisk: return "PhysicalDisk";
        case Kind::Unknown: return "Unknown";
        }
        return "Unknown";
    }

    constexpr const char* OpticalMedia(Kind value, bool hasBacking) noexcept
    {
        return value != Kind::Dvd ? "NotApplicable" : hasBacking ? "Mounted" : "Empty";
    }

    constexpr const char* OriginName(Origin value) noexcept
    {
        return value == Origin::GuestTools ? "GuestTools" : "Configured";
    }

    constexpr bool HasTransientInventory(Evidence value) noexcept
    {
        return value == Evidence::RuntimeAcknowledged || value == Evidence::TransitionUnverified;
    }
}
