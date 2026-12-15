// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ConfigurationManager.h"
#include "CheckpointDiskConsolidation.h"
#include "CheckpointArtifactNative.h"
#include "NativeProductionHostRecovery.h"
#include <chrono>
#include <algorithm>
#include <optional>

namespace NanaBox
{
    // This is a host transaction deadline, independent of a guest freeze timer.
    // Once pause completed during the lease, the saved cut cannot be changed by
    // the guest. The short lease must not be extended to cover host file copies.
    class NativeProductionContinuationDeadline
    {
        using Clock=std::chrono::steady_clock;
        Clock::time_point Expires=Clock::now()+std::chrono::minutes(5);
    public:
        void Require()const
        {if(Clock::now()>=Expires)throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT,L"The production checkpoint host transaction exceeded its deadline. Retained continuation state must be recovered before retrying.");}
        DWORD WaitMilliseconds()const
        {
            Require();auto left=std::chrono::duration_cast<std::chrono::milliseconds>(Expires-Clock::now()).count();
            return static_cast<DWORD>((std::max)(1ll,(std::min)(static_cast<long long>(left),1000ll)));
        }
    };

    class NativeProductionContinuationJournal
    {
        CheckpointCatalogStore Store;
        CheckpointCatalogSnapshot Catalog,Operation;
        std::wstring Configuration;
        std::string Before;
        nlohmann::json Payload;
    public:
        NativeProductionContinuationJournal(std::wstring const& configuration,std::string const& before,
            std::string const& epoch,std::uint64_t generation,std::optional<std::uint64_t> revision)
            :Store(configuration),Configuration(configuration),Before(before)
        {
            Catalog=Store.Read();if(Store.ReadOperation().Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if(revision&&Catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            GUID id{};winrt::check_hresult(::CoCreateGuid(&id));
            Payload={{"CheckpointId",winrt::to_string(::FromGuid(id))},{"OriginalConfiguration",nlohmann::json::parse(before)},
                {"ExpectedConfigurationContent",before},{"Consistency","GuestQuiesced"},{"CreatedDisks",nlohmann::json::array()},
                {"ArtifactReferenceProtocol",1},{"ContinuationCapture",true},{"SourceRuntimeEpoch",epoch},
                {"SourceRuntimeGeneration",generation},{"PausedCutConfirmed",false},{"ContinuationSaved",false}};
            Operation=Store.BeginOperation(Catalog,"Create",Payload);
        }
        void ConfirmPausedCut()
        {Payload["PausedCutConfirmed"]=true;Operation=Store.AdvanceOperation(Operation,"ContinuationPaused",Payload);}
        void SaveTarget(std::string const& path)
        {
            if(!Payload.at("PausedCutConfirmed").get<bool>()||path.empty())throw winrt::hresult_illegal_method_call();
            Payload["ResumeStateFile"]=path;Operation=Store.AdvanceOperation(Operation,"SavingContinuation",Payload);
        }
        void SavedPublished(std::string const& expectedSavedContent)
        {
            auto pending=Store.ReadOperation();
            if(!pending.Exists||pending.Value.at("Id")!=Operation.Value.at("Id")||pending.Value.at("Payload").contains("NextConfiguration"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Operation=pending;Payload=pending.Value.at("Payload");
            auto content=::ReadAllTextFromUtf8TextFile(Configuration);auto saved=DeserializeConfiguration(content);
            auto source=DeserializeConfiguration(Before);source.SaveStateFile=saved.SaveStateFile;
            if(content!=expectedSavedContent||SerializeConfiguration(source)!=SerializeConfiguration(saved)||
                !Payload.at("PausedCutConfirmed").get<bool>()||saved.SaveStateFile.empty()||
                ::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(saved.SaveStateFile).c_str()).c_str(),
                    ::GetAbsolutePath(winrt::to_hstring(Payload.at("ResumeStateFile").get<std::string>()).c_str()).c_str()))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Payload["OriginalConfiguration"]=nlohmann::json::parse(content);Payload["ExpectedConfigurationContent"]=content;
            Payload["ContinuationSaved"]=true;Operation=Store.AdvanceOperation(Operation,"ContinuationSaved",Payload);
        }
        void RequireRetainedSave(std::string const& epoch,std::string const& target)const
        {
            auto current=Store.ReadOperation();
            if(!current.Exists||current.Value.at("Id")!=Operation.Value.at("Id")||
                current.Value.at("Payload").at("SourceRuntimeEpoch")!=epoch||
                current.Value.at("Payload").at("ResumeStateFile")!=target||
                current.Value.at("Payload").contains("NextConfiguration")||
                !current.Value.at("Payload").at("CreatedDisks").empty())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        }
        void PrepareOriginalContinuation(std::string const& savedContent)
        {
            auto pending=Store.ReadOperation();auto catalog=Store.Read();
            if(!pending.Exists||pending.Value.at("Id")!=Operation.Value.at("Id")||
                !pending.Value.at("Payload").value("ContinuationSaved",false)||
                ::ReadAllTextFromUtf8TextFile(Configuration)!=savedContent)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto const& payload=pending.Value.at("Payload");
            bool original=payload.at("ExpectedConfigurationContent")==savedContent&&
                !payload.contains("NextConfiguration")&&payload.at("CreatedDisks").empty();
            bool recoveredOriginal=catalog.Value.value("LastOperationId",std::string())==Id()&&
                payload.at("ExpectedConfigurationContent")==savedContent&&!payload.contains("NextConfiguration");
            bool captured=catalog.Value.value("LastOperationId",std::string())==Id()&&
                payload.contains("NextConfiguration")&&
                SerializeConfiguration(DeserializeConfiguration(payload.at("NextConfiguration").dump()))==
                    SerializeConfiguration(DeserializeConfiguration(savedContent));
            if(!original&&!recoveredOriginal&&!captured)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Payload=payload;Payload["AuthorizedContinuationContent"]=savedContent;
            Operation=Store.AdvanceOperation(pending,NativeProductionAwaitingThawPhase,Payload);
        }
        void TryRecordThawWitness(std::string const& currentContent,std::string const& continuationContent,
            std::string const& continuedEpoch,std::string const& nonce)noexcept
        {
            // Failure of this extra durability aid never suppresses the
            // original token-authorized thaw. Missing evidence keeps the fence.
            try
            {
                if(continuedEpoch.empty()||continuationContent.empty()||
                    ::ReadAllTextFromUtf8TextFile(Configuration)!=currentContent)return;
                auto pending=Store.ReadOperation();auto published=Store.Read();
                if(!pending.Exists||!published.Exists||pending.Value.at("Id")!=Operation.Value.at("Id")||
                    !CanArmProductionThawWitness(pending.Value)||
                    !MatchNativeProductionThawCatalog(pending.Value,published.Value,published.Value.at("Revision").get<std::uint64_t>()))return;
                auto receipt=pending.Value.at("Payload");
                if(receipt.contains(NativeProductionThawWitnessKey)||receipt.at("AuthorizedContinuationContent")!=continuationContent)return;
                auto original=DeserializeConfiguration(continuationContent);
                auto current=DeserializeConfiguration(currentContent);
                if(original.SaveStateFile.empty()||!current.SaveStateFile.empty())return;
                original.SaveStateFile.clear();
                if(SerializeConfiguration(original)!=SerializeConfiguration(current))return;
                receipt[NativeProductionThawWitnessKey]={{"Version",1},{"RuntimeEpoch",CanonicalNativeCheckpointId(continuedEpoch)},
                    {"OperationNonce",nonce},{"ConfigurationContent",currentContent}};
                auto candidate=pending.Value;candidate["Payload"]=receipt;
                if(!ReadNativeProductionThawWitness(candidate))return;
                Operation=Store.AdvanceOperation(pending,NativeProductionAwaitingThawPhase,std::move(receipt));
            }
            catch(...){}
        }
        void CompleteConfirmedThaw(std::string const& currentContent,std::string const& continuationContent={},
            std::string const& exactThawEpoch={})
        {
            auto pending=Store.ReadOperation();auto original=DeserializeConfiguration(continuationContent.empty()?Before:continuationContent);
            original.SaveStateFile.clear();auto current=DeserializeConfiguration(currentContent);
            if(!current.SaveStateFile.empty()||SerializeConfiguration(original)!=SerializeConfiguration(current)||
                ::ReadAllTextFromUtf8TextFile(Configuration)!=currentContent)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto published=Store.Read();
            if(published.Value.value("LastOperationId",std::string())==Id())
            {
                // Publication may commit before final journal retirement fails.
                // Exact committed operation evidence makes that retry idempotent.
                if(pending.Exists)
                {
                    if(pending.Value.at("Id")!=Operation.Value.at("Id"))
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    if(!exactThawEpoch.empty()&&!continuationContent.empty()&&
                        pending.Value.at("Phase")==NativeProductionAwaitingThawPhase)
                    {
                        auto receipt=pending.Value.at("Payload");
                        if(receipt.at("AuthorizedContinuationContent")!=continuationContent||
                            receipt.at("PausedCutConfirmed")!=true||receipt.at("ContinuationSaved")!=true||
                            CanonicalNativeCheckpointId(receipt.at("SourceRuntimeEpoch").get<std::string>())==exactThawEpoch)
                            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                        receipt.erase(NativeProductionThawWitnessKey);
                        receipt["GuestThawConfirmed"]=true;
                        receipt["ThawRuntimeEpoch"]=exactThawEpoch;
                        receipt["ThawConfigurationContent"]=currentContent;
                        pending=Store.AdvanceOperation(pending,NativeProductionThawReceiptPhase,std::move(receipt));
                    }
                    Store.CompleteOperation(pending);CompleteCheckpointArtifactPublication(Configuration,pending);
                }
                return;
            }
            if(!pending.Exists||pending.Value.at("Id")!=Operation.Value.at("Id")||
                pending.Value.at("Payload").contains("NextConfiguration")||
                !pending.Value.at("Payload").at("CreatedDisks").empty())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Payload=pending.Value.at("Payload");Payload["ExpectedConfigurationContent"]=currentContent;
            Payload["OriginalConfiguration"]=nlohmann::json::parse(currentContent);
            Payload["GuestThawConfirmed"]=true;
            Operation=Store.AdvanceOperation(pending,"ContinuationThawed",Payload);
            (void)PublishCheckpointArtifactOperation(Configuration,Store,Catalog,Operation,Catalog.Value);
        }
        std::string Id()const{return Operation.Value.at("Id").get<std::string>();}
        void RetainPendingSave(nlohmann::json const& native)
        {
            Payload["NativeSavePending"]=true;Payload["NativeSave"]=native;
            Operation=Store.AdvanceOperation(Operation,"ContinuationNativeSavePending",Payload);
        }
        // Only used after the source owner's save rollback has returned, before
        // any disk children were created. No unknown native operation is closed.
        void AbortRolledBackSource(bool retainThawFence=false)
        {
            if(::ReadAllTextFromUtf8TextFile(Configuration)!=Before)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto pending=Store.ReadOperation();if(!pending.Exists||pending.Value.at("Id")!=Operation.Value.at("Id"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto payload=pending.Value.at("Payload");
            if(payload.contains("NextConfiguration")||!payload.at("CreatedDisks").empty())throw winrt::hresult_illegal_method_call();
            payload["ExpectedConfigurationContent"]=Before;payload["OriginalConfiguration"]=nlohmann::json::parse(Before);
            pending=Store.AdvanceOperation(pending,"ContinuationRolledBack",payload);
            (void)PublishCheckpointArtifactOperation(Configuration,Store,Catalog,pending,Catalog.Value,retainThawFence);
        }
    };
}
