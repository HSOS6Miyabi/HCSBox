// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string>
#include <string_view>

namespace NanaBox::HostedSystems
{
    enum class RecoveryObservation { Conflict, Uncertain, Live, Absent, CleanupPending, AlreadyReleased };

    inline bool IsHostedReleaseAction(std::string_view action) noexcept
    { return action == "Stop" || action == "Delete" || action == "CancelAttach"; }

    inline bool CanResumeHostedRelease(std::string_view action, std::string_view phase) noexcept
    { return IsHostedReleaseAction(action) &&
        (phase == "Pending" || phase == "Uncertain" || phase == "Cleaning"); }

    enum class StagedMountRecovery { None, VerifyAndRelease, ResumeRelease };

    inline bool IsStagedMountIntent(std::string_view action, std::string_view phase) noexcept
    {
        return action == "Attach" && (phase == "Pending" || phase == "Uncertain" || phase == "Absent");
    }

    // A mount can be fully published before the outer Attach acknowledgment
    // or native Create intent. Absence alone is not proof of a mounted receipt.
    inline StagedMountRecovery ClassifyStagedMountRecovery(std::string_view action, std::string_view phase,
        bool currentCreateUnacknowledged, bool runtimeObserved) noexcept
    {
        using Result = StagedMountRecovery;
        if (!currentCreateUnacknowledged || runtimeObserved) return Result::None;
        if (IsStagedMountIntent(action,phase)) return Result::VerifyAndRelease;
        if (action == "CancelAttach" && CanResumeHostedRelease(action,phase)) return Result::ResumeRelease;
        return Result::None;
    }

    // A rebind changes the selected parent, not the child epoch or the old
    // release receipt. A receipt from a different parent runtime is historical
    // evidence only. The caller must also verify both protected creator archives
    // and exact child absence. No active provider can use this exception.
    template<class Journal>
    bool CanReadReboundRelease(std::string_view action, std::string_view phase,
        bool receiptCleared, std::string const& epoch, Journal const& journal)
    {
        if (!IsHostedReleaseAction(action) || phase != "Released" || !receiptCleared || epoch.empty())
            return false;
        bool recovered = false;
        for (auto entry = journal.rbegin(); entry != journal.rend(); ++entry)
        {
            if (entry->at("Epoch") != epoch) return false;
            auto const& operation = entry->at("Action");
            auto const& state = entry->at("Phase");
            if (operation == "Recover")
            {
                if (state == "Complete") recovered = true;
                continue;
            }
            // Delete publishes its own intent before checking the old receipt.
            // Recovering that Delete cannot certify an earlier pending rebind.
            if (operation == "Delete" && (state == "Pending" || state == "Uncertain"))
            {
                recovered = false;
                continue;
            }
            return operation == "Rebind" &&
                (state == "Complete" || (state == "Pending" && recovered));
        }
        return false;
    }

    struct HostedAttachmentStatus
    {
        char const* Evidence;
        bool NeedsAttention;
    };

    // Readback only: no status grants cleanup or mutation authority. A stopped
    // object that is still in inventory is Present, not Absent.
    inline HostedAttachmentStatus DescribeHostedAttachment(std::string_view action,
        std::string_view phase, bool exactChildAbsent) noexcept
    {
        if (phase == "Released")
            return exactChildAbsent && IsHostedReleaseAction(action) ?
                HostedAttachmentStatus{"ReleaseRecorded",false} : HostedAttachmentStatus{"ObservationConflict",true};
        if ((phase == "Cleaning" || phase == "Absent" || action == "Attach" || action == "Delete" || action == "CancelAttach") && !exactChildAbsent)
            return {"ObservationConflict",true};
        if (phase == "Cleaning" || action == "CancelAttach")
            return CanResumeHostedRelease(action,phase) ?
                HostedAttachmentStatus{"CleanupIncomplete",true} : HostedAttachmentStatus{"ObservationConflict",true};
        if (phase == "Pending" || phase == "Uncertain")
            return action == "Create" && exactChildAbsent ?
                HostedAttachmentStatus{"CreationOutcomeUnverified",true} : HostedAttachmentStatus{"IntentUnsettled",true};
        if ((phase == "Absent" || phase == "Live") && exactChildAbsent)
            return {"ChildAbsentReleaseUnproven",true};
        if (phase == "Live") return {"ChildPresent",false};
        return {"ObservationConflict",true};
    }

    enum class HostedStartPreview { Unverified, AlreadyRunning, StartExisting, CreateThenStart };

    // Preview is not admission: the confirmed path still revalidates parent,
    // credential transfer, storage and native identity before acting.
    inline HostedStartPreview PreviewHostedStart(std::string_view phase, std::string_view nativeState,
        bool nativeAbsent, std::string_view attachment) noexcept
    {
        using P=HostedStartPreview;
        if (!nativeAbsent && attachment=="ChildPresent")
        {
            if (phase=="Running" && nativeState=="Running") return P::AlreadyRunning;
            if (phase=="Created" && nativeState=="Created") return P::StartExisting;
        }
        if (nativeAbsent && (phase=="Registered" || phase=="Stopped") &&
            (attachment=="ReleaseRecorded" || (phase=="Registered" && attachment=="NoCurrentAttachmentRecorded")))
            return P::CreateThenStart;
        return P::Unverified;
    }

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
        if (action == "CancelAttach")
            return exactChildAbsent && CanResumeHostedRelease(action,phase) ? Result::CleanupPending : Result::Conflict;
        if (phase == "Absent") return exactChildAbsent ? Result::Absent : Result::Conflict;
        if ((action == "Delete" || action == "Attach") && !exactChildAbsent) return Result::Conflict;
        if (phase != "Live" && phase != "Pending" && phase != "Uncertain") return Result::Conflict;
        if (action == "Create" && phase != "Live" && exactChildAbsent) return Result::Uncertain;
        return exactChildAbsent ? Result::Absent : Result::Live;
    }
}
