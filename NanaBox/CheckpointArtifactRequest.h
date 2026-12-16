// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <vector>

namespace NanaBox
{
    enum class CheckpointArtifactAction { Analyze,Preview,Reclaim,Recover };
    struct CheckpointArtifactRequest
    {
        CheckpointArtifactAction Action=CheckpointArtifactAction::Analyze;
        std::uint64_t ExpectedLedgerRevision=0;
        std::vector<std::string> Artifacts;
    };
    inline bool IsCheckpointArtifactAction(std::string const& action)
    {return action=="AnalyzeArtifacts"||action=="PreviewArtifactSelection"||action=="ReclaimArtifacts"||action=="RecoverArtifactDeletion";}
    inline CheckpointArtifactRequest ParseCheckpointArtifactRequest(nlohmann::json const& value)
    {
        if(!value.is_object()||!value.at("Version").is_number_integer()||value.at("Version")!=1||!value.at("Action").is_string())throw std::invalid_argument("Invalid checkpoint storage request");
        CheckpointArtifactRequest result;auto action=value.at("Action").get<std::string>();std::set<std::string> allowed{"Version","Action"};
        if(action=="AnalyzeArtifacts")result.Action=CheckpointArtifactAction::Analyze;
        else if(action=="RecoverArtifactDeletion")result.Action=CheckpointArtifactAction::Recover;
        else if(action=="ReclaimArtifacts"||action=="PreviewArtifactSelection")
        {
            result.Action=action=="ReclaimArtifacts"?CheckpointArtifactAction::Reclaim:CheckpointArtifactAction::Preview;allowed.emplace("ExpectedLedgerRevision");allowed.emplace("ArtifactIds");
            auto const& revision=value.at("ExpectedLedgerRevision");
            if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))throw std::invalid_argument("An exact artifact ledger revision is required");
            result.ExpectedLedgerRevision=revision.get<std::uint64_t>();auto const& ids=value.at("ArtifactIds");
            if(!ids.is_array()||ids.empty()||ids.size()>64)throw std::invalid_argument("Select between one and 64 checkpoint artifacts");
            std::set<std::string> unique;
            for(auto const& item:ids)
            {
                auto id=CanonicalNativeCheckpointId(item.get<std::string>());if(!unique.emplace(id).second)throw std::invalid_argument("Duplicate checkpoint artifact selection");
                result.Artifacts.push_back(std::move(id));
            }
        }
        else throw std::invalid_argument("Unsupported checkpoint storage request");
        for(auto const& [key,entry]:value.items())
            if(!allowed.count(key))throw std::invalid_argument("Unknown checkpoint storage request field");
        return result;
    }

    // The manager may submit only an explicitly selected subset of the
    // currently displayed census. The backend still revalidates its revision
    // and every dependency before authorizing storage reclamation.
    inline nlohmann::json BuildReviewedCheckpointArtifactReclaimRequest(nlohmann::json const& analysis,
        std::vector<std::string> const& selected)
    {
        if(!analysis.is_object()||!analysis.at("Version").is_number_integer()||analysis.at("Version")!=1||
            !analysis.at("CensusComplete").is_boolean()||analysis.at("CensusComplete")!=true||
            !analysis.at("Candidates").is_array()||analysis.at("Candidates").size()>64)
            throw std::invalid_argument("A complete, bounded checkpoint storage census is required");
        nlohmann::json request={{"Version",1},{"Action","ReclaimArtifacts"},
            {"ExpectedLedgerRevision",analysis.at("LedgerRevision")},{"ArtifactIds",selected}};
        auto parsed=ParseCheckpointArtifactRequest(request);
        std::set<std::string> offered;
        for(auto const& item:analysis.at("Candidates"))
            if(!offered.emplace(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())).second)
                throw std::invalid_argument("Duplicate checkpoint artifact candidate");
        for(auto const& id:parsed.Artifacts)
            if(!offered.count(id))throw std::invalid_argument("The selected artifact is not in the displayed census");
        request["ArtifactIds"]=std::move(parsed.Artifacts);
        return request;
    }
}
