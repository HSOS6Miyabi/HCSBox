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

    struct OnlinePivotEvidence
    {
        // A process can host several runtime generations. An uncertain cut
        // from an old one cannot describe the current native owner.
        std::uint64_t InFlightGeneration=0,UnverifiedGeneration=0;
        constexpr void Begin(std::uint64_t generation) noexcept
        {
            if(generation)InFlightGeneration=generation;
        }
        constexpr void AcceptPublication(std::uint64_t generation) noexcept
        {
            if(InFlightGeneration==generation)InFlightGeneration=0;
        }
        constexpr void RecordUnverified(std::uint64_t generation) noexcept
        {
            if(generation)UnverifiedGeneration=generation;
            if(InFlightGeneration==generation)InFlightGeneration=0;
        }
        constexpr bool AppliesTo(std::uint64_t generation) const noexcept
        {
            return generation!=0&&(InFlightGeneration==generation||UnverifiedGeneration==generation);
        }
    };

    constexpr Evidence SelectEvidence(bool utilityVm, bool running, bool transition,
        bool onlinePivotUnverified=false) noexcept
    {
        if (utilityVm) return Evidence::NotApplicable;
        if (transition || onlinePivotUnverified) return Evidence::TransitionUnverified;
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

    // OpticalMedia is a legacy retained-record label, not HCS/guest
    // readback. Spell out the backing evidence on each slot for consumers
    // that display rows without their containing inventory.
    constexpr const char* OpticalMediaState(Kind kind, bool hasBacking, Evidence evidence) noexcept
    {
        if(kind!=Kind::Dvd||evidence==Evidence::NotApplicable)return "NotApplicable";
        switch(evidence)
        {
        case Evidence::ConfiguredOnly:return hasBacking?"ConfiguredWithImage":"ConfiguredEmpty";
        case Evidence::RuntimeAcknowledged:return hasBacking?"OwnerAcknowledgedImage":"OwnerAcknowledgedEmpty";
        default:return "Unverified";
        }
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
