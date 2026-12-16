// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <cstdint>
#include <string>
#include <utility>

namespace NanaBox
{
    inline bool SupportsNativeProductionContinuationCapture(bool savedStateEligible,bool paused)
    {return savedStateEligible&&!paused;}

    inline void RequireNativeProductionContinuationJournal(nlohmann::json const& operation,
        std::string const& id,std::string const& expectedConfiguration)
    {
        if(!operation.is_object()||operation.at("Id")!=id||operation.at("Kind")!="Create")
            throw std::invalid_argument("The production continuation operation identity changed.");
        auto const& payload=operation.at("Payload");
        for(auto key:{"ContinuationCapture","ContinuationSaved","PausedCutConfirmed"})
            if(!payload.at(key).is_boolean()||!payload.at(key).get<bool>())
                throw std::invalid_argument("The production continuation journal does not prove a saved, quiesced pause cut.");
        if(payload.at("Consistency")!="GuestQuiesced"||payload.at("ExpectedConfigurationContent")!=expectedConfiguration||
            !payload.at("CreatedDisks").is_array()||!payload.at("CreatedDisks").empty()||payload.contains("NextConfiguration"))
            throw std::invalid_argument("The production continuation journal cannot begin this storage capture.");
    }
    // A guest filesystem freeze is not a snapshot of HCS's persistent guest
    // or runtime state. The public SaveOptions expose ToFile and AsTemplate;
    // neither documents an independent, live persistent-state export.
    // https://learn.microsoft.com/virtualization/api/hcs/schemareference
    inline constexpr char NativeOnlineProductionStateLimitation[] =
        "Online production capture cannot consistently capture persistent guest/firmware or runtime state on this backend. Shut down the VM before creating a production checkpoint, or select Standard (or allow fallback to Standard).";

    template<typename Configuration>
    bool SupportsNativeOnlineProductionStateCapture(Configuration const& configuration)
    {
        return configuration.GuestStateFile.empty()&&configuration.RuntimeStateFile.empty();
    }

    template<typename Configuration>
    void RequireNativeOnlineProductionStateCapture(Configuration const& configuration)
    {
        if(!SupportsNativeOnlineProductionStateCapture(configuration))
            throw std::invalid_argument(NativeOnlineProductionStateLimitation);
    }

    enum class NativeCheckpointStateRecord { Unknown, Recorded, Malformed };

    // For listing only: validate the bounded witness vocabulary without
    // comparing against saved configuration or opening any state file.
    inline NativeCheckpointStateRecord InspectNativeCheckpointStateRecord(nlohmann::json const& record)
    {
        auto witness=record.find("StateCapture");
        if(witness==record.end())return NativeCheckpointStateRecord::Unknown;
        if(!witness->is_object()||witness->size()!=4)return NativeCheckpointStateRecord::Malformed;
        auto version=witness->find("Version");
        if(version==witness->end()||!version->is_number_integer()||*version!=1)
            return NativeCheckpointStateRecord::Malformed;
        auto valid=[&](char const* key,char const* empty)
        {
            auto value=witness->find(key);
            return value!=witness->end()&&(*value==empty||*value=="Captured");
        };
        return valid("GuestState","Transient")&&valid("RuntimeState","Transient")&&valid("MemoryState","Absent")?
            NativeCheckpointStateRecord::Recorded:NativeCheckpointStateRecord::Malformed;
    }

    inline NativeCheckpointStateRecord ReadNativeCheckpointDisplayStateRecord(nlohmann::json const& record)
    {
        // Raw data, when present, wins over any projected label.
        if(record.contains("StateCapture"))return InspectNativeCheckpointStateRecord(record);
        auto status=record.find("StateCaptureStatus");
        if(status!=record.end()&&*status=="Recorded")return NativeCheckpointStateRecord::Recorded;
        if(status!=record.end()&&*status=="Malformed")return NativeCheckpointStateRecord::Malformed;
        return NativeCheckpointStateRecord::Unknown;
    }

    inline char const* NativeCheckpointStateRecordName(NativeCheckpointStateRecord state) noexcept
    {
        if(state==NativeCheckpointStateRecord::Recorded)return "Recorded";
        if(state==NativeCheckpointStateRecord::Malformed)return "Malformed";
        return "Unknown";
    }

    template<typename Configuration>
    nlohmann::json NativeCheckpointStateCaptureWitness(Configuration const& configuration)
    {
        return {{"Version",1},
            {"GuestState",configuration.GuestStateFile.empty()?"Transient":"Captured"},
            {"RuntimeState",configuration.RuntimeStateFile.empty()?"Transient":"Captured"},
            {"MemoryState",configuration.SaveStateFile.empty()?"Absent":"Captured"}};
    }

    template<typename Configuration>
    void RequireNativeCheckpointStateCaptureWitness(nlohmann::json const& witness,Configuration const& frozen)
    {
        if(!witness.is_object()||!witness.contains("Version")||!witness.at("Version").is_number_integer()||
            witness!=NativeCheckpointStateCaptureWitness(frozen))
            throw std::invalid_argument("The checkpoint persistent-state capture witness does not match its saved configuration.");
    }

    // Configuration evidence only: no host capability, file identity, or
    // stopped ownership is established by this result.
    template<typename Configuration>
    nlohmann::json BuildNativeCheckpointRestorePreflight(std::string const& selectedId,std::uint64_t catalogRevision,
        nlohmann::json const& record,Configuration const& saved,Configuration const& destination,
        bool matchingVm,bool localOwnerHeld,bool pendingJournal)
    {
        using Json=nlohmann::json;
        auto savedState=NativeCheckpointStateCaptureWitness(saved);
        auto destinationState=NativeCheckpointStateCaptureWitness(destination);
        auto blockers=Json::array();
        if(!matchingVm)blockers.push_back("VmIdentityMismatch");
        if(localOwnerHeld)blockers.push_back("LocalRuntimeOrTransitionHeld");
        if(pendingJournal)blockers.push_back("PendingCheckpointRecovery");
        auto witness="LegacyUnrecorded";
        if(record.contains("StateCapture"))
        {
            try
            {
                RequireNativeCheckpointStateCaptureWitness(record.at("StateCapture"),saved);
                witness="MatchesSavedConfiguration";
            }
            catch(std::invalid_argument const&)
            {
                witness="Mismatch";
                blockers.push_back("SavedStateWitnessMismatch");
            }
        }
        else
        {
            if(saved.GuestStateFile.empty()&&!destination.GuestStateFile.empty())
                blockers.push_back("LegacyGuestStateOmitted");
            if(saved.RuntimeStateFile.empty()&&!destination.RuntimeStateFile.empty())
                blockers.push_back("LegacyRuntimeStateOmitted");
        }
        savedState.erase("Version");
        destinationState.erase("Version");
        for(auto key:{"GuestState","RuntimeState","MemoryState"})
            if(destinationState.at(key)=="Captured")destinationState[key]="Configured";
        return {{"Version",1},{"Success",true},{"ReadOnly",true},{"Id",selectedId},{"CatalogRevision",catalogRevision},
            {"RestorePreflight",{{"SavedStateWitness",witness},{"SavedState",std::move(savedState)},
                {"DestinationConfigurationState",std::move(destinationState)},{"KnownBlockers",std::move(blockers)},
                {"HostCompatibilityTested",false},{"FileIdentitiesVerified",false},{"StoppedOwnershipVerified",false}}}};
    }

    // An older online checkpoint may have discarded its state paths. Its
    // original configuration is available only while the journal is retained.
    // Do not publish that transaction after learning its state was omitted.
    template<typename Configuration>
    void RequireNativeOnlineCheckpointRetainedState(Configuration const& original,Configuration const& frozen)
    {
        if((!original.GuestStateFile.empty()&&frozen.GuestStateFile.empty())||
            (!original.RuntimeStateFile.empty()&&frozen.RuntimeStateFile.empty()))
            throw std::invalid_argument("The online checkpoint omitted persistent guest/firmware or runtime state. Its files and pending journal must be retained; a complete checkpoint cannot be published.");
    }

    template<typename Configuration>
    void RequireNativeLegacyCheckpointStateRestore(Configuration const& frozen,Configuration const& current)
    {
        if((frozen.GuestStateFile.empty()&&!current.GuestStateFile.empty())||
            (frozen.RuntimeStateFile.empty()&&!current.RuntimeStateFile.empty()))
            throw std::invalid_argument("This older checkpoint has no persistent-state capture witness and omits state currently used by this VM. A complete firmware/runtime restore cannot be proven. Its checkpoint and files were retained; automatic restore was refused.");
    }
}
