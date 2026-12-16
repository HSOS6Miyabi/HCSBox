// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <limits>
#include <set>
#include <utility>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    enum class NativePublicationState { Unpublished, Committed, Conflict };

    // Source absence is not a result for an unresolved online pivot or a
    // retained production continuation. Even a published-looking phase
    // needs the actual recovery path to settle its journal before release.
    inline bool PendingCheckpointJournalRetainsRuntimeReferences(nlohmann::json const* operation)
    {
        if(!operation)return false; // The protected store proved no journal exists.
        if(!operation->is_object()||!operation->contains("Payload")||!operation->at("Payload").is_object())return true;
        // Unknown and malformed operation records are not proof of an
        // ordinary offline operation; leave their runtime references fenced.
        if(!operation->contains("Kind")||!operation->at("Kind").is_string())return true;
        auto const& kind=operation->at("Kind").get_ref<std::string const&>();
        if(kind!="Create"&&kind!="Restore"&&kind!="Consolidate"&&kind!="RemoveGraph")return true;
        auto const& payload=operation->at("Payload");
        for(auto const* key:{"OnlineCapture","ContinuationCapture"})
        {
            if(!payload.contains(key))continue;
            auto const& flag=payload.at(key);
            if(!flag.is_boolean()||flag.get<bool>())return true;
        }
        if(!operation->contains("Phase")||!operation->at("Phase").is_string())return true;
        auto const& phase=operation->at("Phase").get_ref<std::string const&>();
        if(phase.find_first_not_of(" \t\r\n")==std::string::npos)return true;
        // Legacy/inconsistent flags cannot turn a recognizable online phase
        // into an ordinary offline journal.
        return phase.rfind("Online",0)==0||phase.rfind("Continuation",0)==0||
            phase=="PivotingOnlineDisk"||phase=="SavingContinuation";
    }

    // A complete Restore must agree with the selected checkpoint's parent
    // witnesses and its durable child-creation journal, independent of any
    // published catalog marker. Partial preparations never enter this check.
    inline void RequireNativeRestoreDiskJournal(nlohmann::json const& payload,nlohmann::json const& checkpointDisks)
    {
        auto invalid=[](){throw std::invalid_argument("Restore disk receipts do not match the selected checkpoint and creation journal");};
        auto const& created=payload.at("CreatedDisks");auto const& active=payload.at("ActiveDisks");
        if(!created.is_array()||!active.is_array()||!checkpointDisks.is_array()||active.size()>256||
            created.size()!=active.size()||checkpointDisks.size()!=active.size())invalid();
        bool versioned=payload.contains("RestoreDiskJournalVersion");
        if(versioned&&(!payload.at("RestoreDiskJournalVersion").is_number_integer()||
            payload.at("RestoreDiskJournalVersion")!=1||created!=active))invalid();
        std::set<std::pair<std::string,std::uint32_t>> addresses;
        std::set<std::string> childIdentities,parentIdentities;
        for(std::size_t i=0;i<active.size();++i)
        {
            auto const& source=checkpointDisks.at(i);auto const& row=active.at(i);auto const& intent=created.at(i);
            for(auto key:{"ControllerId","Location","Parent","ParentInfo"})
                if(row.at(key)!=source.at(key))invalid();
            auto controller=row.at("ControllerId").get<std::string>();auto const& lun=row.at("Location");
            if(!lun.is_number_integer()||(!lun.is_number_unsigned()&&lun.get<std::int64_t>()<0)||
                lun.get<std::uint64_t>()>=64||controller.empty()||!addresses.emplace(controller,lun.get<std::uint32_t>()).second)invalid();
            auto parent=row.at("Parent").get<std::string>();auto child=row.at("Child").get<std::string>();
            auto parentId=row.at("ParentInfo").at("BackingIdentity").get<std::string>();
            auto childId=row.at("ChildInfo").at("BackingIdentity").get<std::string>();
            if(parent.empty()||child.empty()||parent==child||parentId.empty()||childId.empty()||
                !childIdentities.emplace(childId).second)invalid();
            parentIdentities.emplace(parentId);
            // Older writers recorded only the exact Parent/Child intent pair.
            // Do not treat a malformed versioned receipt as a legacy intent.
            if(!versioned&&(!intent.is_object()||intent.size()!=2||intent.at("Parent")!=parent||intent.at("Child")!=child))invalid();
        }
        for(auto const& childId:childIdentities)if(parentIdentities.count(childId))invalid();
    }

    // A LastOperationId match alone is insufficient: a crash can leave the
    // committed catalog beside a reverted configuration. Never retire the
    // journal in that state, or write a configuration from a stale revision.
    // Caller additionally verifies the live file identities and VM ownership.
    inline NativePublicationState NativeCheckpointPublicationState(
        nlohmann::json const& catalog, nlohmann::json const& operation,
        std::string const& content)
    {
        using State = NativePublicationState;
        try
        {
            auto revision = [](nlohmann::json const& value)
            {
                if (!value.is_number_integer() ||
                    (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
                    throw std::invalid_argument("Invalid checkpoint revision");
                return value.get<std::uint64_t>();
            };
            auto base = revision(operation.at("BaseRevision"));
            auto current = revision(catalog.at("Revision"));
            auto id = operation.at("Id").get<std::string>();
            if (id.empty() || base == (std::numeric_limits<std::uint64_t>::max)())
                return State::Conflict;
            if (catalog.value("LastOperationId", std::string()) != id)
                return current == base ? State::Unpublished : State::Conflict;
            if (current != base + 1) return State::Conflict;

            auto const& payload = operation.at("Payload");
            auto const& kind = operation.at("Kind");
            if(payload.contains("NoOpCatalog"))
            {
                // A new no-op settlement must preserve the complete preimage
                // catalogue and configuration; the marker alone is not proof.
                auto expected=payload.at("NoOpCatalog");
                if((kind!="Create"&&kind!="Restore")||operation.at("Phase")!="AbandonedPreparationReady"||
                    !expected.is_object()||revision(expected.at("Revision"))!=base||
                    payload.contains("NextConfiguration")||payload.contains("Checkpoint")||payload.contains("ActiveDisks")||
                    payload.at("ExpectedConfigurationContent")!=content)
                    return State::Conflict;
                expected["Revision"]=current;expected["LastOperationId"]=id;
                return expected==catalog?State::Committed:State::Conflict;
            }
            if (!payload.contains("NextConfiguration"))
            {
                // Recovery of an abandoned preparation can publish a no-op
                // catalog revision. Its caller still checks the original bytes.
                if ((kind == "Create" || kind == "Restore") &&
                    !payload.contains("Checkpoint") && !payload.contains("ActiveDisks"))
                    return State::Committed;
                return State::Conflict;
            }
            auto const& next = payload.at("NextConfiguration");
            if (!next.is_object() || nlohmann::json::parse(content) != next)
                return State::Conflict;
            if (kind == "RemoveGraph" || kind == "Consolidate")
            {
                auto expected = payload.at("NextCatalog");
                expected["Revision"] = current;
                expected["LastOperationId"] = id;
                return expected == catalog ? State::Committed : State::Conflict;
            }
            if (catalog.at("CurrentParentId") != payload.at("CheckpointId"))
                return State::Conflict;
            if (kind == "Restore")
                return catalog.at("ActiveDisks") == payload.at("ActiveDisks") ?
                    State::Committed : State::Conflict;
            if (kind != "Create") return State::Conflict;
            auto const& checkpoint = payload.at("Checkpoint");
            if (checkpoint.at("Id") != payload.at("CheckpointId") ||
                catalog.at("ActiveDisks") != checkpoint.at("Disks"))
                return State::Conflict;
            for (auto const& item : catalog.at("Checkpoints"))
                if (item == checkpoint) return State::Committed;
        }
        catch (std::exception const&) { return State::Conflict; }
        return State::Conflict;
    }

    inline bool IsNativeStoppedDeletionJournal(nlohmann::json const& operation)
    {
        if(!operation.is_object()||!operation.contains("Kind"))return false;
        auto const& kind=operation.at("Kind");
        return kind=="Delete"||kind=="Consolidate"||kind=="RemoveGraph";
    }

    // Readback of protected metadata only. An old Delete journal has no
    // exact merge-completion contract and must never be replayed or retired
    // from an operation marker alone.
    inline nlohmann::json DescribeNativeStoppedDeletionReadback(nlohmann::json const& listingCatalog,
        nlohmann::json const& operation,std::string const* content=nullptr)
    {
        if(!IsNativeStoppedDeletionJournal(operation))return nullptr;
        auto result=[](char const* status,bool allowExistingRecovery)
        {
            return nlohmann::json{{"Version",1},{"StoppedDeletionReadback",true},{"Status",status},
                {"RequiresStoppedRecovery",true},{"CanAttemptStoppedRecovery",allowExistingRecovery},
                {"TargetIdentitiesVerified",false},{"LegacyMergeReplayAllowed",false}};
        };
        if(operation.at("Kind")=="Delete")return result("LegacyDeletionRetained",false);
        if(!content)return result("PublicationNotReported",true); // Preserve older listing behavior for modern journals.
        try
        {
            auto catalog=listingCatalog;
            for(auto key:{"PendingOperation","Policy","RuntimeRunning","OnlineStandardStateSupported","OnlineProductionStateSupported"})
                catalog.erase(key);
            auto publication=NativeCheckpointPublicationState(catalog,operation,*content);
            if(publication==NativePublicationState::Committed)return result("ExactDeletionPublication",true);
            if(publication==NativePublicationState::Conflict)return result("DeletionMetadataConflict",false);
            auto const& payload=operation.at("Payload");
            if(payload.at("ExpectedConfigurationContent")==*content)return result("DeletionPublicationIncomplete",true);
            if(payload.contains("NextConfiguration")&&payload.at("NextConfiguration").is_object()&&
                payload.contains("NextCatalog")&&payload.at("NextCatalog").is_object()&&
                nlohmann::json::parse(*content)==payload.at("NextConfiguration"))
                return result("DeletionConfigurationOnly",true);
        }
        catch(std::exception const&){}
        return result("DeletionMetadataConflict",false);
    }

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

    inline constexpr char NativeOnlineThawPendingPhase[] = "OnlineAwaitingGuestThaw";
    inline constexpr char NativeOnlineThawRecordedPhase[] = "OnlineGuestThawRecorded";
    enum class NativeOnlineThawState { Conflict, Awaiting, Recorded };

    // A receipt can retire only its already-published cut, for the exact
    // runtime generation and configuration. No RPC capability is serialized.
    inline NativeOnlineThawState ClassifyNativeOnlineThaw(
        nlohmann::json const& catalog, nlohmann::json const& operation,
        std::string const& content, std::string const& operationId,
        std::string const& runtimeEpoch, std::uint64_t generation)
    {
        using State = NativeOnlineThawState;
        try
        {
            if (operationId.empty() || runtimeEpoch.empty() || !generation ||
                operation.at("Id") != operationId || operation.at("Kind") != "Create")
                return State::Conflict;
            auto const& phase = operation.at("Phase");
            if (phase != NativeOnlineThawPendingPhase && phase != NativeOnlineThawRecordedPhase)
                return State::Conflict;
            auto const& payload = operation.at("Payload");
            auto const& ownerGeneration = payload.at("RuntimeGeneration");
            if (payload.at("OnlineCapture") != true || payload.value("ContinuationCapture", false) ||
                payload.at("CutConfirmed") != true || payload.at("RuntimeEpoch") != runtimeEpoch ||
                !ownerGeneration.is_number_integer() ||
                (!ownerGeneration.is_number_unsigned() && ownerGeneration.get<std::int64_t>() < 0) ||
                ownerGeneration.get<std::uint64_t>() != generation)
                return State::Conflict;
            RequireNativeOnlineCheckpointRecoveryState(payload);
            if (NativeCheckpointPublicationState(catalog, operation, content) != NativePublicationState::Committed ||
                payload.at("Checkpoint").at("Disks") != payload.at("CreatedDisks") ||
                payload.at("Checkpoint").at("Mode") != "Production" ||
                payload.at("Checkpoint").at("Consistency") != "GuestQuiesced")
                return State::Conflict;
            if (phase == NativeOnlineThawRecordedPhase)
                return payload.at("GuestThawConfirmed") == true ? State::Recorded : State::Conflict;
            return !payload.contains("GuestThawConfirmed") ? State::Awaiting : State::Conflict;
        }
        catch (std::exception const&) { return State::Conflict; }
    }
}
