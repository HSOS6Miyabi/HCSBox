// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include "NativeProductionThawWitness.h"
#include <cstdint>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    inline constexpr char NativeProductionThawReceiptPhase[]="ContinuationThawRecorded";

    // Only produced after saved continuation startup, exact native owner
    // verification, authenticated guest thaw and a committed catalog.
    inline bool HasNativeProductionThawReceipt(nlohmann::json const& operation)
    {
        if(operation.at("Phase")!=NativeProductionThawReceiptPhase)return false;
        auto const& payload=operation.at("Payload");
        return payload.at("PausedCutConfirmed")==true&&payload.at("ContinuationSaved")==true&&
            payload.at("GuestThawConfirmed")==true&&payload.at("ThawRuntimeEpoch").is_string()&&
            !payload.at("ThawRuntimeEpoch").get_ref<std::string const&>().empty()&&
            payload.at("ThawConfigurationContent").is_string()&&
            !payload.at("ThawConfigurationContent").get_ref<std::string const&>().empty()&&
            payload.at("AuthorizedContinuationContent").is_string()&&
            !payload.at("AuthorizedContinuationContent").get_ref<std::string const&>().empty();
    }

    // Projection of the existing protected journal, not a new authority. HCS
    // exposes results by HCS_OPERATION handle, with no public reopen-by-id API.
    // An old operation id, source absence, and VMRS existence prove no result.
    inline nlohmann::json InspectLostHostProductionSave(nlohmann::json const& operation,
        std::string const& expectedEpoch,std::uint64_t revision)
    {
        if(!operation.is_object()||!operation.contains("Id")||!operation.at("Id").is_string()||
            operation.at("Id").get<std::string>().empty()||!operation.contains("Phase")||
            !operation.at("Phase").is_string()||operation.at("Phase").get<std::string>().empty()||
            !operation.contains("Kind")||!operation.at("Kind").is_string()||
            !operation.contains("Payload")||!operation.at("Payload").is_object())
            throw std::invalid_argument("The protected checkpoint operation is malformed");
        auto const& payload=operation.at("Payload");
        if(expectedEpoch.empty()||operation.at("Kind")!="Create"||!payload.contains("ContinuationCapture")||
            !payload.at("ContinuationCapture").is_boolean()||!payload.at("ContinuationCapture").get<bool>()||
            !payload.contains("SourceRuntimeEpoch")||!payload.at("SourceRuntimeEpoch").is_string()||
            payload.at("SourceRuntimeEpoch").get<std::string>().empty()||payload.at("SourceRuntimeEpoch").get<std::string>()!=expectedEpoch||!payload.contains("CreatedDisks")||
            !payload.at("CreatedDisks").is_array())
            throw std::invalid_argument("The protected journal does not describe this original production owner");
        // CreatedDisks counts journaled child-creation intents, not all
        // references in the original runtime lease (which also owns source disks).
        auto const& disks=payload.at("CreatedDisks");
        for(auto const& disk:disks)
            if(!disk.is_object()||!disk.contains("Parent")||!disk.at("Parent").is_string()||
                disk.at("Parent").get<std::string>().empty()||!disk.contains("Child")||
                !disk.at("Child").is_string()||disk.at("Child").get<std::string>().empty())
                throw std::invalid_argument("The protected continuation disk journal is malformed");
        bool thawRecorded=HasNativeProductionThawReceipt(operation);
        bool liveWitness=ReadNativeProductionThawWitness(operation).has_value();
        return {{"Version",1},{"Success",true},{"CatalogRevision",revision},
            {"SourceRuntimeEpoch",expectedEpoch},{"OperationId",operation.at("Id")},
            {"JournalPhase",operation.at("Phase")},{"RecoveryContextAvailable",false},
            {"State",thawRecorded?"ThawRecordedJournalPending":liveWitness?"LiveGuestThawWitnessUnconfirmed":"OriginalHostContextUnavailable"},
            {"NativeSaveOutcome",thawRecorded?"Succeeded":"Unknown"},
            {"Terminal",thawRecorded},{"FenceRequired",true},{"GuestThawConfirmed",thawRecorded},
            {"StoppedJournalReconcileAvailable",thawRecorded},
            {"LiveGuestThawWitnessAvailable",liveWitness},
            {"AutomaticReconcileImplemented",false},{"CleanupAuthorized",false},
            {"RetainRamAndAllDiskReferences",true},{"JournalCreatedDiskCount",disks.size()},
            {"Reason",thawRecorded?"CommittedCatalogAndGuestThawRecorded":
                liveWitness?"ExactContinuedGuestWitnessNotYetObserved":"OriginalNativeOperationAndGuestThawCapabilityUnavailable"},
            {"RequiredAction",thawRecorded?"ReconcileAfterNativeOwnerExit":
                liveWitness?"ObserveThawIfExactContinuedOwnerStillRunning":"PreserveOriginalExecutionAndProtectedJournalForExplicitRecovery"}};
    }
}
