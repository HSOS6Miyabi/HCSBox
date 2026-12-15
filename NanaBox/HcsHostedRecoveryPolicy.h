// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::HostedSystems
{
    enum class RecoveryObservation { Conflict, Uncertain, Live, Absent, CleanupPending, AlreadyReleased };

    inline bool IsHostedReleaseAction(std::string_view action) noexcept
    { return action == "Stop" || action == "Delete"; }

    inline bool CanResumeHostedRelease(std::string_view action, std::string_view phase) noexcept
    { return IsHostedReleaseAction(action) &&
        (phase == "Pending" || phase == "Uncertain" || phase == "Cleaning"); }

    // Absence proves neither terminal Create nor guest storage release. A
    // prior durable release receipt may be read back, never inferred.
    inline RecoveryObservation ClassifyHostedRecovery(std::string_view action, std::string_view phase,
        bool exactChildAbsent) noexcept
    {
        using Result = RecoveryObservation;
        if (action != "Attach" && action != "Create" && action != "Start" && !IsHostedReleaseAction(action))
            return Result::Conflict;
        if (phase == "Released")
            return exactChildAbsent && IsHostedReleaseAction(action) ? Result::AlreadyReleased : Result::Conflict;
        if (phase == "Cleaning")
            return exactChildAbsent && IsHostedReleaseAction(action) ? Result::CleanupPending : Result::Conflict;
        if (phase == "Absent") return exactChildAbsent ? Result::Absent : Result::Conflict;
        if (action == "Delete" && !exactChildAbsent) return Result::Conflict;
        if (phase != "Live" && phase != "Pending" && phase != "Uncertain") return Result::Conflict;
        if (action == "Create" && phase != "Live" && exactChildAbsent) return Result::Uncertain;
        return exactChildAbsent ? Result::Absent : Result::Live;
    }
}
