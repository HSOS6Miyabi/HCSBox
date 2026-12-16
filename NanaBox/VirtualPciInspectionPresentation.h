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
    enum class PublicationState { NotReported, ConfigurationCommitUnconfirmed, FinalJournalPublicationUnconfirmed, Committed };
    struct Summary
    {
        LedgerState State = LedgerState::Unavailable;
        PublicationState Publication = PublicationState::NotReported;
    };
    inline Summary Parse(nlohmann::json const& reply)
    {
        Summary output;
        if(!reply.value("Success",false))return output;
        if(!reply.contains("SelectedDeviceEvidence"))return output;
        auto const& value=reply.at("SelectedDeviceEvidence");
        if(!value.is_object())return output;
        auto const state=value.value("State",std::string());
        auto const publication=value.find("PublicationState");
        if(publication!=value.end()&&publication->is_string()&&
            (state=="RecordedInOwnerLedger"||state=="NotInOwnerLedger"))
        {
            if(*publication=="ConfigurationCommitUnconfirmed")output.Publication=PublicationState::ConfigurationCommitUnconfirmed;
            else if(*publication=="FinalJournalPublicationUnconfirmed")output.Publication=PublicationState::FinalJournalPublicationUnconfirmed;
            else if(*publication=="Committed")output.Publication=PublicationState::Committed;
        }
        if(state=="RecordedInOwnerLedger")output.State=LedgerState::Recorded;
        else if(state=="NotInOwnerLedger")output.State=LedgerState::NotRecorded;
        else if(state=="NativeOutcomeUnknown")output.State=LedgerState::UnknownOutcome;
        else if(state=="InstanceSpellingMismatch")output.State=LedgerState::WrongSpelling;
        else if(state=="EpochExited")output.State=LedgerState::Exited;
        return output;
    }
}
