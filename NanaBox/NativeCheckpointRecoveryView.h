// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include "NativeCheckpointRecoveryPolicy.h"
#include "NativeCheckpointCatalogEvidence.h"
#include "NativeProductionHostRecovery.h"
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <utility>

namespace NanaBox
{
    enum class CheckpointOnlineThawAdvice
    {
        RefreshCatalog, PreserveConflict, StoppedValidatePublication, LiveRetryThaw,
        LiveFinishRecordedReceipt, StoppedValidateCut, StoppedValidateRecordedReceipt, PreserveUnverified
    };

    inline bool CheckpointRecoveryReportedFlag(nlohmann::json const& recovery,char const* key)
    {
        auto value=recovery.find(key);
        return value!=recovery.end()&&value->is_boolean()&&*value==true;
    }

    inline std::string_view OnlineThawCatalogEvidenceText(nlohmann::json const& recovery)
    {
        auto evidence=recovery.find("CatalogCutEvidence");
        if(evidence==recovery.end())return "NotReported";
        if(!evidence->is_string())return {};
        return evidence->get_ref<std::string const&>();
    }

    // Presentation only. Never infer why a live retry was withheld or treat
    // an exited runtime as proof that stopped recovery will succeed.
    inline CheckpointOnlineThawAdvice DescribeCheckpointOnlineThawAdvice(nlohmann::json const& recovery)
    {
        using Advice=CheckpointOnlineThawAdvice;
        if(!CheckpointRecoveryReportedFlag(recovery,"OnlineThawFence"))return Advice::PreserveUnverified;
        auto evidence=OnlineThawCatalogEvidenceText(recovery);
        if(evidence=="NotReported")return Advice::RefreshCatalog;
        if(evidence=="Conflict")return Advice::PreserveConflict;
        if(evidence=="AtBaseRevision")
            return CheckpointRecoveryReportedFlag(recovery,"CanAttemptStoppedRecovery")?
                Advice::StoppedValidatePublication:Advice::PreserveUnverified;
        if(evidence!="PublishedEntry")return Advice::PreserveUnverified;
        bool const recorded=CheckpointRecoveryReportedFlag(recovery,"GuestThawReceiptRecorded");
        if(CheckpointRecoveryReportedFlag(recovery,"CanRetryOnlineThaw"))
            return recorded?Advice::LiveFinishRecordedReceipt:Advice::LiveRetryThaw;
        if(CheckpointRecoveryReportedFlag(recovery,"CanAttemptStoppedRecovery"))
            return recorded?Advice::StoppedValidateRecordedReceipt:Advice::StoppedValidateCut;
        return Advice::PreserveUnverified;
    }

    inline OnlineCheckpointCatalogEvidence ReadOnlineCheckpointCatalogEvidence(
        nlohmann::json const& operation,nlohmann::json const* catalog)
    {
        using Evidence=OnlineCheckpointCatalogEvidence;
        using Json=nlohmann::json;
        if(!catalog)return Evidence::NotReported;
        try
        {
            auto revision=[](Json const& value)
            {
                if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0))
                    throw std::invalid_argument("Invalid checkpoint revision");
                return value.get<std::uint64_t>();
            };
            auto const base=revision(operation.at("BaseRevision")),current=revision(catalog->at("Revision"));
            auto const id=operation.at("Id").get<std::string>();
            if(id.empty())return Evidence::Conflict;
            auto const last=catalog->value("LastOperationId",Json());
            if(!last.is_null()&&!last.is_string())return Evidence::Conflict;
            auto const same=last==id;
            if(!same||base==(std::numeric_limits<std::uint64_t>::max)()||current!=base+1)
                return ClassifyOnlineCheckpointCatalog(base,current,same,false);
            auto const& payload=operation.at("Payload");
            auto const& checkpoint=payload.at("Checkpoint");
            auto const& checkpointId=checkpoint.at("Id");
            auto const& entries=catalog->at("Checkpoints");
            if(!entries.is_array()||entries.size()>4096||checkpointId!=payload.at("CheckpointId")||
                checkpointId!=catalog->at("CurrentParentId")||catalog->at("ActiveDisks")!=checkpoint.at("Disks"))
                return Evidence::Conflict;
            bool matched=false;
            for(auto const& entry:entries)
            {
                if(!entry.is_object()||entry.value("Id",Json())!=checkpointId)continue;
                if(matched||entry!=checkpoint)return Evidence::Conflict;
                matched=true;
            }
            return ClassifyOnlineCheckpointCatalog(base,current,same,matched);
        }
        catch(std::exception const&){return Evidence::Conflict;}
    }

    // Read-only projection, never a proof of the currently attached HCS disk.
    // A compact table preserves all 256 SCSI rows inside the List wire budget.
    // Only backing-file identities are projected; configurations, paths and
    // guest lease identities/tokens never cross this boundary.
    inline nlohmann::json BuildNativeCheckpointPendingRecovery(nlohmann::json const& operation,
        nlohmann::json const* catalog=nullptr)
    {
        using Json=nlohmann::json;
        if(operation.is_null())return nullptr;
        auto text=[](Json const& object,char const* key,std::size_t limit)->std::string
        {
            if(!object.is_object()||!object.contains(key)||!object.at(key).is_string())return {};
            auto value=object.at(key).get<std::string>();
            return value.size()<=limit&&value.find('\0')==value.npos?value:std::string();
        };
        auto flag=[](Json const& object,char const* key)
        {return object.is_object()&&object.contains(key)&&object.at(key).is_boolean()&&object.at(key).get<bool>();};
        auto object=[](Json const& value,char const* key)
        {return value.is_object()&&value.contains(key)&&value.at(key).is_object();};
        auto backing=[&](Json const& disk,char const* key)->std::string
        {
            if(!object(disk,key))return {};
            auto value=text(disk.at(key),"BackingIdentity",53);auto split=value.find(':');
            if(split==value.npos||!split||split>20||value.size()!=split+33)return {};
            if(!std::all_of(value.begin(),value.begin()+split,[](char c){return c>='0'&&c<='9';})||
                !std::all_of(value.begin()+split+1,value.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');}))return {};
            return value;
        };
        Json result={{"Version",1},{"LastPhase",text(operation,"Phase",128)},
            {"RequiresStoppedRecovery",true},{"CanAttemptStoppedRecovery",false},
            {"RequiresAuthoritativeEvidence",false},{"AutomaticReconcileImplemented",false},
            {"CurrentAttachmentsVerified",false},{"DiskIdentitySource","ProtectedOperationJournal"},
            {"OnlineCapture",false},{"CutConfirmed",false},{"JournalStructureReady",false},
            {"DiskDiagnosticsComplete",true},{"DiskCount",0},{"Controllers",Json::array()},
            {"DiskColumns",Json::array({"ControllerIndex","Location","PivotState","ParentBackingIdentity","ChildBackingIdentity"})},
            {"Disks",Json::array()},{"Status","StoppedValidationRequired"},{"Reason","CoordinatorMustValidateJournalAndFileIdentities"}};
        if(!object(operation,"Payload"))
        {result["Status"]="InvalidJournal";result["Reason"]="OperationPayloadMissing";return result;}
        auto const& payload=operation.at("Payload");bool online=flag(payload,"OnlineCapture");
        result["OnlineCapture"]=online;result["CutConfirmed"]=flag(payload,"CutConfirmed");
        if(flag(payload,"ContinuationCapture"))
        {
            result["CanAttemptStoppedRecovery"]=false;
            result["PendingProductionSave"]=true;
            result["SourceRuntimeEpoch"]=text(payload,"SourceRuntimeEpoch",38);
            try
            {
                auto projection=ProjectLostProductionContinuationEvidence(operation,catalog,
                    catalog?catalog->at("Revision").get<std::uint64_t>():0);
                for(auto key:{"CatalogPublicationEvidence","GuestThawReceiptRecorded",
                    "StoppedJournalReconcileAvailable","LiveGuestThawWitnessAvailable","Reason"})
                    result[key]=projection.at(key);
                result["Status"]=projection.at("State");
            }
            catch(std::exception const&)
            {
                result["Status"]="InvalidJournal";
                result["Reason"]="ProductionContinuationEvidenceMalformed";
            }
            return result;
        }
        if(!online)
        {result["CanAttemptStoppedRecovery"]=true;return result;}
        result["Status"]="ManualEvidenceRequired";
        bool valid=text(operation,"Kind",32)=="Create"&&payload.contains("CreatedDisks")&&payload.at("CreatedDisks").is_array();
        if(!valid){result["Status"]="InvalidJournal";result["Reason"]="OnlineDiskJournalMissing";return result;}
        auto const& disks=payload.at("CreatedDisks");result["DiskCount"]=disks.size();
        if(disks.size()>256)
        {result["DiskDiagnosticsComplete"]=false;result["Status"]="InvalidJournal";result["Reason"]="DiskCountExceedsScsiTopology";return result;}
        std::vector<std::string> controllers;bool attempted=false,confirmed=false,allConfirmed=!disks.empty();
        std::vector<std::pair<std::string,std::uint32_t>> addresses;
        for(auto const& disk:disks)
        {
            auto controller=text(disk,"ControllerId",128),state=text(disk,"PivotState",32);
            std::uint32_t location=64;
            if(disk.is_object()&&disk.contains("Location"))
            {
                auto const& value=disk.at("Location");
                if(value.is_number_integer()&&(value.is_number_unsigned()||value.get<std::int64_t>()>=0)&&value.get<std::uint64_t>()<64)
                    location=value.get<std::uint32_t>();
            }
            auto parent=backing(disk,"ParentInfo"),child=backing(disk,"ChildInfo");
            auto address=std::pair{controller,location};
            if(controller.empty()||location>=64||parent.empty()||parent==child||
                std::find(addresses.begin(),addresses.end(),address)!=addresses.end())valid=false;
            addresses.push_back(address);
            auto found=std::find(controllers.begin(),controllers.end(),controller);
            std::uint32_t index=4;
            if(found!=controllers.end())index=static_cast<std::uint32_t>(found-controllers.begin());
            else if(controllers.size()<4){index=static_cast<std::uint32_t>(controllers.size());controllers.push_back(controller);}
            else{valid=false;result["DiskDiagnosticsComplete"]=false;}
            if(state!="Prepared"&&state!="Attempted"&&state!="Confirmed")
            {state="Unknown";valid=false;attempted=true;}
            attempted=attempted||state=="Attempted";confirmed=confirmed||state=="Confirmed";allConfirmed=allConfirmed&&state=="Confirmed";
            // A preparation may fail before a child file is acknowledged.
            if(state!="Prepared"&&child.empty())valid=false;
            result["Disks"].push_back(Json::array({index,location,state,parent,child}));
        }
        result["Controllers"]=controllers;
        try { RequireNativeOnlineCheckpointRecoveryState(payload); }
        catch(std::exception const&)
        {
            result["Status"]="InvalidJournal";
            result["Reason"]="OnlineRecoveryStateRejectedRetainAllFiles";
            result["CanAttemptStoppedRecovery"]=false;
            result["JournalStructureReady"]=false;
            result["RequiresAuthoritativeEvidence"]=attempted||confirmed;
            return result;
        }
        auto cut=flag(payload,"CutConfirmed");
        bool complete=valid&&allConfirmed&&object(payload,"NextConfiguration")&&object(payload,"OriginalConfiguration")&&
            object(payload,"Checkpoint")&&payload.contains("ExpectedConfigurationContent")&&
            payload.at("ExpectedConfigurationContent").is_string()&&!payload.at("ExpectedConfigurationContent").get_ref<std::string const&>().empty();
        if(complete)
        {
            auto const& record=payload.at("Checkpoint");
            complete=record.contains("Disks")&&record.at("Disks")==disks&&object(record,"Configuration")&&
                text(record,"Consistency",32)=="GuestQuiesced"&&text(record,"Mode",32)=="Production"&&
                !text(record,"Id",64).empty()&&text(record,"Id",64)==text(payload,"CheckpointId",64);
        }
        result["JournalStructureReady"]=complete;
        if(attempted)
        {result["RequiresAuthoritativeEvidence"]=true;result["Reason"]="PivotOutcomeUnknownDoNotGuessAttachment";}
        else if(confirmed&&(!cut||!complete))
        {result["RequiresAuthoritativeEvidence"]=true;result["Reason"]="PartialOrUnconfirmedMultiDiskCut";}
        else if(cut&&complete)
        {
            auto const phase = text(operation, "Phase", 128);
            if (phase == NativeOnlineThawPendingPhase || phase == NativeOnlineThawRecordedPhase)
            {
                result["OnlineThawFence"] = true;
                auto evidence=ReadOnlineCheckpointCatalogEvidence(operation,catalog);
                result["CatalogCutEvidence"]=OnlineCheckpointCatalogEvidenceName(evidence);
                result["GuestThawReceiptRecorded"]=phase==NativeOnlineThawRecordedPhase&&flag(payload,"GuestThawConfirmed");
                result["SourceRuntimeEpoch"] = text(payload, "RuntimeEpoch", 38);
                result["CanRetryOnlineThaw"] = evidence == OnlineCheckpointCatalogEvidence::PublishedEntry &&
                    flag(payload, "OnlineThawRetryAvailable");
                result["CanAttemptStoppedRecovery"] = evidence != OnlineCheckpointCatalogEvidence::Conflict;
                result["Status"] = phase == NativeOnlineThawRecordedPhase ?
                    "OnlineGuestThawRecorded" : "OnlineThawAwaitingAcknowledgement";
                result["Reason"] = "ExactLiveOwnerOrStoppedRecoveryRequired";
            }
            else
            {
                result["Status"]="ConfirmedCutAwaitingPublication";
                result["Reason"]="StoppedRecoveryMayValidateAndPublishConfirmedCut";
                result["CanAttemptStoppedRecovery"] = true;
            }
        }
        else if(!confirmed&&!cut&&valid&&!payload.contains("NextConfiguration"))
        {result["Status"]="NoPivotRecorded";result["Reason"]="StoppedRecoveryMayRetirePreparationWithoutCreatingCheckpoint";result["CanAttemptStoppedRecovery"]=true;}
        else
        {result["Status"]="InvalidJournal";result["Reason"]="JournalIncompleteDoNotEditOrInferBindings";}
        return result;
    }
}
