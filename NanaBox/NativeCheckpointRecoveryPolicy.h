// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    // A journal is evidence of submitted work, never the actual HCS attachment.
    // Only a wholly unsubmitted preparation or a fully confirmed cut is safe
    // to pass to the stopped owner's subsequent file/configuration verification.
    inline void RequireNativeOnlineCheckpointRecoveryState(nlohmann::json const& payload)
    {
        if (!payload.is_object() || !payload.contains("CreatedDisks") ||
            !payload.at("CreatedDisks").is_array() || payload.at("CreatedDisks").size() > 256 ||
            !payload.contains("CutConfirmed") || !payload.at("CutConfirmed").is_boolean())
            throw std::invalid_argument("Malformed online checkpoint recovery state");
        bool cut = payload.at("CutConfirmed").get<bool>();
        auto const& disks = payload.at("CreatedDisks");
        if (cut && (disks.empty() || !payload.contains("NextConfiguration") || !payload.contains("Checkpoint")))
            throw std::invalid_argument("The confirmed online cut has incomplete publication evidence");
        if (!cut && (payload.contains("NextConfiguration") || payload.contains("Checkpoint")))
            throw std::invalid_argument("An unconfirmed online cut cannot publish a checkpoint");
        for (auto const& disk : disks)
        {
            if (!disk.is_object() || !disk.contains("PivotState") || !disk.at("PivotState").is_string() ||
                disk.at("PivotState").get<std::string>() != (cut ? "Confirmed" : "Prepared"))
                throw std::invalid_argument("An online disk pivot requires authoritative reconciliation");
        }
    }
}
