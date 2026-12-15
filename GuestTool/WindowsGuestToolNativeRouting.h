// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeLedger.h"
#include "WindowsGuestToolNativeOfferTransport.h"
#include <string_view>
#include <optional>

namespace NanaBox::GuestToolOwnedUpdate::Routing
{
    // Intentionally NOT a build option, environment switch, registry value,
    // protocol capability, or deployment setting.
    inline constexpr bool Enabled=false;
    inline constexpr char Resource[]="NativeSignedGuestUpdate";
    inline constexpr char StatusRequest[]="Status";
    inline constexpr char Offline[]="Offline";
    inline constexpr bool ExactStatus(std::string_view resource,std::string_view verb,
        bool exactEnvelope,bool emptySettings)noexcept
    {
        return resource==Resource&&verb==StatusRequest&&exactEnvelope&&emptySettings;
    }

    struct IndependentIncarnation
    {
        Ledger::Id Epoch{};
        Ledger::Process Owner{};
    };
    struct GuestEvidence
    {
        // Intentionally distinct: VM Generation ID cannot supply an epoch,
        // a runtime binding, or a permit. No producer exists in this layer.
        std::optional<IndependentIncarnation> Incarnation;
        std::optional<Ledger::Id> VmGeneration;
    };
    inline bool SameIncarnation(GuestEvidence const& before,GuestEvidence const& current,
        Ledger::Process owner)noexcept
    {
        if(!before.Incarnation||!current.Incarnation||!before.VmGeneration||!current.VmGeneration)
            return false;
        const auto& previous=*before.Incarnation;
        const auto& observed=*current.Incarnation;
        return previous.Epoch!=Ledger::Id{}&&previous.Epoch==observed.Epoch&&Ledger::Known(owner)&&
            previous.Owner==owner&&observed.Owner==owner&&*before.VmGeneration!=Ledger::Id{}&&
            *before.VmGeneration==*current.VmGeneration;
    }

    // All arguments except the offer itself come from local observation or a
    // protected ledger. Do not populate observations from request/ACK bytes.
    inline bool MayOffer(Transport::Binding const& bound,Transport::Frame const& offer,
        Ledger::Record const& verifiedJob,Ledger::Process observedOwner,
        Ledger::Process observedWorker,GuestEvidence const& admitted,GuestEvidence const& current)noexcept
    {
        auto const& operation=offer.Receipt.Operation;
        return SameIncarnation(admitted,current,observedOwner)&&bound.Peer.KernelAuthenticatedParent&&bound.Peer.Connection!=StageDigest{}&&
            Transport::Valid(offer)&&offer.Runtime==bound.Runtime&&
            Ledger::Valid(verifiedJob)&&verifiedJob.State==Ledger::Phase::WorkerVerified&&
            verifiedJob.Runtime==bound.Runtime&&verifiedJob.Operation==operation.Operation&&
            verifiedJob.Manifest==operation.ManifestHash&&observedOwner==verifiedJob.Owner&&
            observedWorker==verifiedJob.Worker&&operation.OwnerPid==observedOwner.Pid&&
            operation.OwnerCreationTime==observedOwner.Creation;
    }
}
