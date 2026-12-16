// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <string>
#include <string_view>

namespace NanaBox::VirtualPciInspectionPresentation
{
    inline bool Current(std::string_view requested, std::uint64_t requestedTicket,
        std::string_view current, std::uint64_t currentTicket, bool visible) noexcept
    {
        return visible&&!requested.empty()&&requested==current&&requestedTicket==currentTicket;
    }
    enum class LedgerState { Unavailable, Recorded, NotRecorded, UnknownOutcome, WrongSpelling, Exited };
    struct Summary
    {
        LedgerState State = LedgerState::Unavailable;
        bool PublicationPending = false;
    };
    inline Summary Parse(nlohmann::json const& reply)
    {
        Summary output;
        if(!reply.value("Success",false))return output;
        output.PublicationPending=reply.value("Phase",std::string())=="NativeSucceeded"&&
            !reply.value("MetadataCommitted",false);
        if(!reply.contains("SelectedDeviceEvidence"))return output;
        auto const& value=reply.at("SelectedDeviceEvidence");
        auto const state=value.value("State",std::string());
        if(state=="RecordedInOwnerLedger")output.State=LedgerState::Recorded;
        else if(state=="NotInOwnerLedger")output.State=LedgerState::NotRecorded;
        else if(state=="NativeOutcomeUnknown")output.State=LedgerState::UnknownOutcome;
        else if(state=="InstanceSpellingMismatch")output.State=LedgerState::WrongSpelling;
        else if(state=="EpochExited")output.State=LedgerState::Exited;
        return output;
    }
}
