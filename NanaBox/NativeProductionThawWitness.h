// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include "NativeCheckpointRequest.h"
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace NanaBox
{
    inline constexpr char NativeProductionAwaitingThawPhase[]="ContinuationAwaitingThaw";
    inline constexpr char NativeProductionThawWitnessKey[]="GuestThawWitness";

    struct NativeProductionThawWitness
    {
        std::string SourceEpoch,ContinuedEpoch,Nonce,Configuration;
    };

    inline bool ValidProductionThawNonce(std::string const& value) noexcept
    {
        return value.size()==64&&value.find_first_not_of("0123456789abcdef")==std::string::npos;
    }
    inline bool CanArmProductionThawWitness(nlohmann::json const& operation)
    {
        using Json=nlohmann::json;
        if(!operation.is_object()||operation.value("Kind",Json())!="Create"||
            operation.value("Phase",Json())!=NativeProductionAwaitingThawPhase||
            !operation.contains("Payload")||!operation.at("Payload").is_object())return false;
        auto const& payload=operation.at("Payload");
        return payload.value("ContinuationCapture",Json())==true&&payload.value("PausedCutConfirmed",Json())==true&&
            payload.value("ContinuationSaved",Json())==true&&!payload.contains("GuestThawConfirmed")&&
            payload.contains("AuthorizedContinuationContent")&&payload.at("AuthorizedContinuationContent").is_string()&&
            !payload.at("AuthorizedContinuationContent").get_ref<std::string const&>().empty();
    }
    inline std::optional<NativeProductionThawWitness> ReadNativeProductionThawWitness(nlohmann::json const& operation)
    {
        if(!CanArmProductionThawWitness(operation))return {};
        auto const& payload=operation.at("Payload");
        if(!payload.contains(NativeProductionThawWitnessKey))return {};
        auto const& witness=payload.at(NativeProductionThawWitnessKey);
        if(!witness.is_object()||witness.size()!=4||!witness.contains("Version")||
            !witness.at("Version").is_number_integer()||witness.at("Version")!=1||
            !payload.contains("SourceRuntimeEpoch")||!payload.at("SourceRuntimeEpoch").is_string()||
            !witness.contains("RuntimeEpoch")||!witness.at("RuntimeEpoch").is_string()||
            !witness.contains("OperationNonce")||!witness.at("OperationNonce").is_string()||
            !witness.contains("ConfigurationContent")||!witness.at("ConfigurationContent").is_string())return {};
        NativeProductionThawWitness result{payload.at("SourceRuntimeEpoch").get<std::string>(),
            witness.at("RuntimeEpoch").get<std::string>(),witness.at("OperationNonce").get<std::string>(),
            witness.at("ConfigurationContent").get<std::string>()};
        try
        {
            // The legacy journal carries the exact spelling from HCS; the
            // guest wire has always used the canonical epoch from Freeze.
            result.SourceEpoch=CanonicalNativeCheckpointId(result.SourceEpoch);
            if(CanonicalNativeCheckpointId(result.ContinuedEpoch)!=result.ContinuedEpoch)return {};
        }
        catch(std::invalid_argument const&){return {};}
        if(result.SourceEpoch==result.ContinuedEpoch||!ValidProductionThawNonce(result.Nonce)||result.Configuration.empty())return {};
        return result;
    }
    inline bool MatchNativeProductionThawCatalog(nlohmann::json const& operation,
        nlohmann::json const& catalog,std::uint64_t revision)
    {
        using Json=nlohmann::json;
        if(!operation.is_object()||!catalog.is_object()||!operation.contains("BaseRevision")||
            !operation.contains("Id")||!operation.at("Id").is_string()||
            operation.at("Id").get_ref<std::string const&>().empty()||!catalog.contains("Revision"))return false;
        auto numeric=[](Json const& value)
        {return value.is_number_unsigned()||(value.is_number_integer()&&value.get<std::int64_t>()>=0);};
        auto const& base=operation.at("BaseRevision");auto const& current=catalog.at("Revision");
        return numeric(base)&&numeric(current)&&base.get<std::uint64_t>()!=(std::numeric_limits<std::uint64_t>::max)()&&
            current.get<std::uint64_t>()==revision&&base.get<std::uint64_t>()+1==revision&&
            catalog.value("LastOperationId",Json())==operation.at("Id");
    }
    enum class ProductionThawObservation { NotObserved, IdentityMismatch, MalformedReply, Observed };
    inline ProductionThawObservation ClassifyNativeProductionThawObservation(
        nlohmann::json const& reply,NativeProductionThawWitness const& witness)
    {
        using State=ProductionThawObservation;
        if(!reply.is_object()||reply.size()!=3||
            !reply.contains("Observed")||!reply.at("Observed").is_boolean()||
            !reply.contains("RuntimeEpoch")||!reply.at("RuntimeEpoch").is_string()||
            !reply.contains("OperationNonce")||!reply.at("OperationNonce").is_string())return State::MalformedReply;
        if(reply.at("RuntimeEpoch")!=witness.SourceEpoch||reply.at("OperationNonce")!=witness.Nonce)
            return State::IdentityMismatch;
        return reply.at("Observed").get<bool>()?State::Observed:State::NotObserved;
    }

    inline bool MatchNativeProductionThawObservation(nlohmann::json const& reply,NativeProductionThawWitness const& witness)
    {
        return ClassifyNativeProductionThawObservation(reply,witness)==ProductionThawObservation::Observed;
    }

    // This only labels observations. It neither claims a durable receipt nor
    // releases the existing fence, and never copies guest-supplied fields.
    inline void ProjectNativeProductionThawObservation(nlohmann::json& inspection,ProductionThawObservation observation)
    {
        using State=ProductionThawObservation;
        switch(observation)
        {
        case State::NotObserved:inspection["LiveGuestThawWitnessState"]="NotObserved";break;
        case State::IdentityMismatch:inspection["LiveGuestThawWitnessState"]="IdentityMismatch";break;
        case State::MalformedReply:inspection["LiveGuestThawWitnessState"]="MalformedReply";break;
        case State::Observed:inspection["LiveGuestThawWitnessState"]="ObservedNotRecorded";break;
        }
    }
}
