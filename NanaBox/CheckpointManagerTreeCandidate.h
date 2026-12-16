// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "CheckpointPolicy.h"
#include "CheckpointTree.h"
#include "NativeCheckpointStateCapability.h"
#include <cstdint>
#include <optional>

namespace NanaBox
{
    struct CheckpointManagerTreeCandidate
    {
        std::uint64_t Revision;
        CheckpointTreeLayout Layout;
        std::optional<CheckpointPolicy> Policy;
        std::string CurrentLeaf;
        std::map<std::string, NativeCheckpointStateRecord> StateRecords;
    };

    inline CheckpointManagerTreeCandidate StageCheckpointManagerTree(nlohmann::json const& catalog)
    {
        auto const& revision=catalog.at("Revision");
        if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))
            throw std::invalid_argument("Invalid checkpoint catalog revision");
        auto const& rows=catalog.at("Checkpoints");
        CheckpointManagerTreeCandidate staged{revision.get<std::uint64_t>(),
            BuildCheckpointTree(ParseCheckpointTreeEntries(rows),catalog.value("CurrentParentId",std::string())),
            std::nullopt,{},{}};
        if(catalog.contains("Policy"))staged.Policy=ParseCheckpointPolicy(catalog.at("Policy"));
        auto const& current=staged.Layout.CurrentParentId;
        auto children=staged.Layout.Children.find(current);
        if(!current.empty()&&(children==staged.Layout.Children.end()||children->second.empty()))
            staged.CurrentLeaf=current;
        for(auto const& row:rows)
            staged.StateRecords.emplace(NormalizeCheckpointTreeId(row.at("Id").get<std::string>()),
                ReadNativeCheckpointDisplayStateRecord(row));
        return staged;
    }
}
