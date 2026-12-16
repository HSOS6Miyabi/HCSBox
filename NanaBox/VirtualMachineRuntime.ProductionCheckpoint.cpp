#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsHostedParentMutationGuard.h"
#include "NativeCheckpointCoordinator.h"
#include "NativeProductionContinuation.h"
#include "NativeProductionSavedState.h"
#include "NativeProductionHostRecovery.h"
#include "FailedProductionSaveCleanup.h"
#include "CheckpointGuestLease.h"
#include "CheckpointStorageLocation.h"
#include "CheckpointArtifactFile.h"
#include "HcsStoppedOwnership.h"
#include <limits>
#include <bcrypt.h>
#include <array>
#include <exception>
#include <Mile.Helpers.h>
#include <Mile.Helpers.CppBase.h>

namespace
{
    // The normal original-process reconciliation can still finish when this
    // extra read-only observation is unavailable. It simply leaves no receipt.
    std::string ObserveProductionThawOwner(NanaBox::VirtualMachineConfiguration const& configuration,
        std::string const& epoch)
    {
        try
        {
            auto owner=NanaBox::NativeProductionSavedState::Create(configuration,epoch);
            owner->RequireOwnerState("Running");
            return NanaBox::CanonicalNativeCheckpointId(epoch);
        }
        catch(...){return {};}
    }

    // Hold the exact regular, single-link configuration bytes throughout
    // read-only HCS/VSOCK evidence capture and the protected journal CAS.
    std::string ReadThawWitnessConfiguration(HANDLE file)
    {
        constexpr auto limit=16u*1024u*1024u;
        auto stamp=NanaBox::CheckpointArtifacts::Inspect(file);
        if(!stamp.Length||stamp.Length>limit)throw winrt::hresult_invalid_argument();
        std::string result(static_cast<std::size_t>(stamp.Length),'\0');
        DWORD read=0;
        winrt::check_bool(::ReadFile(file,result.data(),static_cast<DWORD>(result.size()),&read,nullptr));
        if(read!=result.size())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_READ_FAULT));
        auto after=NanaBox::CheckpointArtifacts::Inspect(file);
        if(after.Identity!=stamp.Identity||after.Creation!=stamp.Creation||after.Write!=stamp.Write||
            after.Change!=stamp.Change||after.Length!=stamp.Length)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return result;
    }
}

nlohmann::json NanaBox::VirtualMachineRuntime::CaptureProductionCheckpointWithContinuation(
    std::string const& name,CheckpointPolicy const& policy,std::string const& guestKind,ExitCallback exited,
    std::function<void(char const*)> progress,std::optional<std::uint64_t> revision)
{
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if(!exited||!m_VirtualMachineRunning||m_VirtualMachinePaused||m_PowerTransitionPending||
        policy.Mode!=CheckpointMode::Production||m_Configuration.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled||
        !m_Configuration.AdditionalHcsSettings.empty())
        throw winrt::hresult_illegal_method_call(L"Production continuation requires a running, unpaused VM with supported execution-state devices. GPU reset is not execution-state preservation.");
    bool hasDisk=false;
    for(auto const& disk:m_Configuration.ScsiDevices)
    {
        if(disk.Type==ScsiDeviceType::PhysicalDevice)
            throw winrt::hresult_not_implemented(L"Production continuation cannot capture physical passthrough disks.");
        if(disk.Type==ScsiDeviceType::VirtualDisk)
        {if(disk.Path.empty())throw winrt::hresult_invalid_argument();hasDisk=true;}
    }
    if(!hasDisk)throw winrt::hresult_invalid_argument(L"A production checkpoint needs at least one supported virtual disk.");
    NativeProductionContinuationDeadline deadline;
    auto StateMemory = SavedStateMemoryMiB();
    if(StateMemory>UINT64_MAX/(1024ull*1024))throw winrt::hresult_invalid_argument();
    RequireCheckpointAvailableSpace(::GetAbsolutePath(L"NanaBox.ProductionSpaceProbe.vmrs"),StateMemory*1024ull*1024);
    auto original=m_PersistedConfigurationContent;auto epoch=m_VirtualMachineGuid;auto generation=m_VirtualMachineGeneration;
    if(m_PendingProductionState)
    {
        if(m_PendingProductionState->Recovery||m_PendingProductionState->MutatingOperation())
            throw winrt::hresult_error(E_PENDING,L"A previous production save owns retained native state and must be explicitly reconciled.");
        if(m_PendingProductionState->HasPendingOperation())
            throw winrt::hresult_error(E_PENDING,L"The previous read-only production identity query is still pending; the VM remains unchanged.");
        m_PendingProductionState->CloseIfSettled();
    }
    auto save=NativeProductionSavedState::Create(m_Configuration,epoch);m_PendingProductionState=save;
    auto closeSettledSave=Mile::ScopeExitTaskHandler([&]{save->CloseIfSettled();});
    save->Verify();
    std::array<UCHAR,32> random{};
    winrt::check_hresult(HRESULT_FROM_NT(::BCryptGenRandom(nullptr,random.data(),static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)));
    constexpr char hex[]="0123456789abcdef";std::string nonce;
    for(auto byte:random){nonce+=hex[byte>>4];nonce+=hex[byte&15];}
    auto canonicalEpoch=CanonicalNativeCheckpointId(epoch);
    auto retainedLease=std::make_shared<CheckpointGuestLease>(canonicalEpoch,nonce,guestKind);
    std::shared_ptr<NativeProductionSavedState::RecoveryContext> recovery;
    auto& lease=*retainedLease;bool thawRequired=false,sourceClosed=false,nativeSaved=false,allowThaw=true,freezeAttempted=false,freezeRejected=false;
    auto thaw=[&]()
    {
        if(!thawRequired||lease.Token().empty())return;
        if(!m_VirtualMachineRunning||m_PowerTransitionPending)throw winrt::hresult_illegal_method_call(L"Restore the retained production continuation before confirming guest thaw.");
        if(m_VirtualMachinePaused)SetPaused(false);
        if(recovery&&recovery->SourceReleased&&recovery->Continued&&nativeSaved)
            recovery->Journal->TryRecordThawWitness(m_PersistedConfigurationContent,recovery->ContinuationContent,
                m_VirtualMachineGuid,lease.Nonce());
        // New HCS transport identity; the saved guest still owns the original
        // lease identity. A timeout does not rebind or manufacture a thaw.
        ThawGuestCheckpoint(winrt::guid(m_VirtualMachineGuid),lease.OriginalEpoch(),lease.Nonce(),lease.Token());
        lease.AcceptThaw({{"Thawed",true}});thawRequired=false;if(recovery)recovery->Thawed=true;
    };
    auto finallyThaw=Mile::ScopeExitTaskHandler([&]()
    {
        // Metadata retirement failure must not prevent thaw of a known live
        // source. Never resume an owner with ambiguous saved publication/exit.
        if(allowThaw&&thawRequired&&m_VirtualMachineRunning&&!m_PowerTransitionPending)try{thaw();}catch(...){}
    });
    auto stopped=std::make_shared<winrt::handle>(::CreateEventW(nullptr,TRUE,FALSE,nullptr));winrt::check_pointer(stopped->get());
    auto instance=m_VirtualMachine;
    auto event=instance->SystemExited.add([stopped](auto const&){::SetEvent(stopped->get());});
    struct RemoveEvent
    {
        winrt::com_ptr<ComputeSystem> Instance;decltype(event) Token;
        ~RemoveEvent(){if(Instance)try{Instance->SystemExited.remove(Token);}catch(...){}}
    } remove{instance,event};
    auto retainedJournal=std::make_shared<NativeProductionContinuationJournal>(m_ConfigurationFilePath,original,epoch,generation,revision);
    auto& journal=*retainedJournal;
    recovery=std::make_shared<NativeProductionSavedState::RecoveryContext>();
    recovery->Lease=retainedLease;recovery->Journal=retainedJournal;recovery->Before=original;
    recovery->Generation=generation;recovery->Stopped=stopped;
    // Preallocate observer ownership before native submission. Every throw after
    // Save acceptance keeps the same lease and observer, including Publish and
    // Terminate failures; catch paths never manufacture a replacement token.
    recovery->RemoveExitObserver=[instance,event]{instance->SystemExited.remove(event);};
    auto retainRecovery=[&]()
    {
        save->Recovery=recovery;remove.Instance=nullptr;
    };
    auto releaseSource=[&]()
    {
        recovery->SourceReleased=true;sourceClosed=true;
        if(recovery->RemoveExitObserver){recovery->RemoveExitObserver();recovery->RemoveExitObserver={};}
        instance=nullptr;remove.Instance=nullptr;save->CloseExitedSourceHandles();
    };
    auto finishRecovery=[&]()
    {
        if(!recovery->Thawed)throw winrt::hresult_error(E_PENDING,L"Original guest thaw remains unconfirmed.");
        auto thawEpoch=recovery->SourceReleased&&recovery->Continued?
            ObserveProductionThawOwner(m_Configuration,m_VirtualMachineGuid):std::string();
        journal.CompleteConfirmedThaw(m_PersistedConfigurationContent,recovery->ContinuationContent,thawEpoch);
        save->ConfirmReconciled();m_PendingProductionState.reset();
    };
    std::string savedContent;
    NativeCheckpointResult result;
    try
    {
        if(progress)progress("Freezing guest for production continuation");
        deadline.Require();freezeAttempted=true;thawRequired=true;
        auto response=FreezeGuestCheckpoint(winrt::guid(epoch),canonicalEpoch,nonce,guestKind);
        freezeRejected=lease.ConfirmsNotFrozen(response);
        if(freezeRejected){thawRequired=false;throw winrt::hresult_error(E_FAIL,L"The guest explicitly declined this freeze; no checkpoint was attempted.");}
        lease.AcceptFreeze(response,std::chrono::steady_clock::now());
        auto statusStarted=std::chrono::steady_clock::now();
        lease.AcceptActiveStatus(CheckGuestCheckpointLease(winrt::guid(epoch),canonicalEpoch,nonce,lease.Token()),statusStarted);
        SaveAndStop([&]
        {
            // SaveAndStop has synchronously completed Pause at this point.
            // No guest watchdog can execute after this cut until continuation.
            if(!m_VirtualMachinePaused||m_VirtualMachineGeneration!=generation||m_VirtualMachineGuid!=epoch)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            lease.RequireCutBudget();deadline.Require();journal.ConfirmPausedCut();
        },[&](winrt::hstring const& options)
        {
            auto document=nlohmann::json::parse(winrt::to_string(options));
            // Keep the exact native save destination, not a second RAM copy.
            auto path=document.at("SaveStateFilePath").get<std::string>();
            journal.SaveTarget(path);retainRecovery();
            try {save->Save(options,deadline);}
            catch(SaveStateNativePending const&){throw;}
            catch(...)
            {
                auto nativeFailure=std::current_exception();
                // SaveStateTransaction will resume its source on this exception.
                // Prove the exact paused owner before authorizing that rollback;
                // an unknown/mismatched query takes the no-rollback fence path.
                try {save->RequirePausedOwner();CleanupFailedProductionSaveTarget();}
                catch(...){throw SaveStateNativePending();}
                std::rethrow_exception(nativeFailure);
            }
            nativeSaved=true;allowThaw=false;
        },[&]{journal.SavedPublished(m_PersistedConfigurationContent);},
            [&]{recovery->Published=true;recovery->TerminationAttempted=true;},
            [&]{recovery->TerminationSubmitted=true;});
        savedContent=m_PersistedConfigurationContent;
        // The saved path is serialized relative to the working directory by
        // SaveAndStop. The journal binds its absolute native destination.
        auto wait=::WaitForSingleObject(stopped->get(),deadline.WaitMilliseconds());
        while(wait==WAIT_TIMEOUT){deadline.Require();wait=::WaitForSingleObject(stopped->get(),deadline.WaitMilliseconds());}
        if(wait!=WAIT_OBJECT_0)winrt::throw_last_error();
        if(!AcceptExit(generation))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        ++m_VirtualMachineGeneration;releaseSource();
        if(progress)progress("Capturing production guest state and disks");
        NativeCheckpointCoordinator coordinator(m_ConfigurationFilePath);
        recovery->StorageCaptureAttempted=true;recovery->CaptureSavedContent=savedContent;
        result=coordinator.CaptureStopped(name,policy,NativeCheckpointConsistency::GuestQuiesced,revision,savedContent,
            journal.Id(),[&]{deadline.Require();});
        auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(result.Configuration);
        if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        m_Configuration=result.Configuration;m_PersistedConfigurationContent=std::move(content);
        recovery->ContinuationContent=m_PersistedConfigurationContent;
        journal.PrepareOriginalContinuation(recovery->ContinuationContent);
        deadline.Require();if(progress)progress("Continuing original guest execution");
        Start(exited,progress,RuntimeStartReason::CheckpointContinuation);recovery->Continued=true;
        allowThaw=true;thaw();finishRecovery();
    }
    catch(SaveStateNativePending const&)
    {
        allowThaw=false;m_PowerTransitionPending=true;retainRecovery();
        // The prior SavingContinuation phase already records the RAM target.
        // A metadata failure here must not cause native handles to be dropped.
        try{journal.RetainPendingSave(save->Inspect());}catch(...){}
        throw winrt::hresult_error(E_PENDING,L"The native save or exact source-owner state remains unresolved. Its original handles, source epoch, journal and RAM target were retained. The guest was not resumed or thawed; cancellation has not been confirmed.");
    }
    catch(...)
    {
        auto failure=std::current_exception();auto captureError=Mile::WinRT::ToHResultError();
        // Retain before attempting synchronous recovery. The attempt itself can
        // fail at publication, owner exit, disk recovery, startup or thaw.
        if(nativeSaved||save->MutatingOperation()||save->Recovery)retainRecovery();
        try
        {
            if(!sourceClosed&&nativeSaved&&m_PersistedConfigurationContent!=original&&
                (m_PowerTransitionPending||::WaitForSingleObject(stopped->get(),0)==WAIT_OBJECT_0))
            {
                // Save/termination succeeded but the post-publication journal
                // update or deadline observation may have failed. Settle the
                // known saved owner, then retry only that exact metadata step.
                if(::WaitForSingleObject(stopped->get(),30000)!=WAIT_OBJECT_0)
                    throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT,L"The saved source has not confirmed exit. Its journal and RAM were retained.");
                if(!AcceptExit(generation))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
                ++m_VirtualMachineGeneration;releaseSource();
                savedContent=m_PersistedConfigurationContent;journal.SavedPublished(savedContent);
            }
            if(sourceClosed&&!m_VirtualMachineRunning)
            {
                NativeCheckpointResult recovered;
                if(!result.Id.empty())
                {
                    // Capture already committed and the first continuation
                    // startup failed. Bind recovery to that returned result,
                    // not to the pre-pivot saved configuration's disk paths.
                    auto committed=std::string("\xEF\xBB\xBF")+SerializeConfiguration(result.Configuration);
                    if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=committed)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    recovered=result;
                }
                else recovered=NativeCheckpointCoordinator(m_ConfigurationFilePath).RecoverStopped({},savedContent);
                if(recovered.Configuration.SaveStateFile.empty())throw winrt::hresult_illegal_method_call(L"The failed production checkpoint has no authoritative continuation RAM. Cold boot was refused.");
                m_Configuration=recovered.Configuration;m_PersistedConfigurationContent=std::string("\xEF\xBB\xBF")+SerializeConfiguration(m_Configuration);
                if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=m_PersistedConfigurationContent)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                recovery->ContinuationContent=m_PersistedConfigurationContent;
                journal.PrepareOriginalContinuation(recovery->ContinuationContent);
                Start(exited,{},RuntimeStartReason::CheckpointContinuation);recovery->Continued=true;allowThaw=true;
            }
            else if(!sourceClosed&&!m_PowerTransitionPending)
            {
                // SaveAndStop's rollback completed with the original owner.
                // Only an unchanged configuration and zero disk outputs permit
                // retiring this preparation journal while that owner is live.
                if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)==original)allowThaw=true;
                bool retainThawFence=freezeAttempted&&!freezeRejected;
                if(retainThawFence)retainRecovery();
                if(m_VirtualMachineRunning&&!m_VirtualMachinePaused)recovery->Continued=true;
                journal.AbortRolledBackSource(retainThawFence);
            }
            thaw();
            if(save->Recovery)finishRecovery();
        }
        catch(...)
        {
            auto recoveryError=Mile::WinRT::ToHResultError();
            if(nativeSaved||save->MutatingOperation()||save->Recovery)
            {
                retainRecovery();allowThaw=false;m_PowerTransitionPending=true;
                // Keep the journal's current disk/publication phase intact.
                // RetainPendingSave here would overwrite a newer capture phase.
            }
            throw winrt::hresult_error(captureError.code(),winrt::hstring(std::wstring(captureError.message().c_str())+
                L"\nProduction continuation or guest thaw is unconfirmed. Retain the saved state and journal; do not treat this checkpoint request as successful.\n"+recoveryError.message().c_str()));
        }
        std::rethrow_exception(failure);
    }
    return {{"Success",true},{"Id",result.Id},{"RequestedMode","Production"},{"ActualMode","Production"},
        {"FellBackToStandard",false},{"CapturedMemory",false},{"GuestQuiesced",true},{"ContinuationUsed",true},
        {"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::InspectPendingProductionSave(std::string const& expectedEpoch,std::uint64_t revision)
{
    CheckpointCatalogStore store(m_ConfigurationFilePath,CheckpointCatalogStore::OpenMode::Existing);
    auto catalog=store.Read();
    if(catalog.Value.at("Revision").get<std::uint64_t>()!=revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto save=m_PendingProductionState;
    if(!save||!save->Recovery||!save->Recovery->Lease||save->Recovery->Lease->Token().empty())
    {
        auto pending=store.ReadOperation();
        if(!pending.Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        auto epoch=CanonicalNativeCheckpointId(expectedEpoch);
        if(CanonicalNativeCheckpointId(pending.Value.at("Payload").at("SourceRuntimeEpoch").get<std::string>())!=epoch)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return InspectLostHostProductionSave(pending.Value,
            pending.Value.at("Payload").at("SourceRuntimeEpoch").get<std::string>(),revision,
            catalog.Exists?&catalog.Value:nullptr);
    }
    if(CanonicalNativeCheckpointId(save->SourceEpoch())!=CanonicalNativeCheckpointId(expectedEpoch))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto result=save->Inspect();result["Success"]=true;result["Version"]=1;result["CatalogRevision"]=revision;
    result["RecoveryContextAvailable"]=true;result["GuestThawConfirmed"]=save->Recovery->Thawed;
    result["ContinuationStarted"]=save->Recovery->Continued;
    result["SavedPublicationConfirmed"]=save->Recovery->Published;
    result["TerminationAttempted"]=save->Recovery->TerminationAttempted;
    result["TerminationSubmitted"]=save->Recovery->TerminationSubmitted;
    result["OriginalOwnerExitConfirmed"]=save->Recovery->SourceReleased;
    result["StorageCaptureStarted"]=save->Recovery->StorageCaptureAttempted;
    result["FailedTargetDeleteRequested"]=save->Recovery->TargetDeleteRequested;
    result["FailedTargetDeleted"]=save->Recovery->TargetDeleted;
    result["FailedTargetReferenceReleased"]=save->Recovery->TargetReferenceReleased;
    result["FailedTargetCleanupResult"]=static_cast<std::int32_t>(save->Recovery->TargetCleanupResult);
    result["FenceRequired"]=true;return result;
}

nlohmann::json NanaBox::VirtualMachineRuntime::ReconcilePendingProductionSave(std::string const& expectedEpoch,
    std::uint64_t revision,ExitCallback exited,bool inspectOnly)
{
    auto inspection=InspectPendingProductionSave(expectedEpoch,revision);
    auto const retained=inspection.value("RecoveryContextAvailable",false);
    if(inspectOnly&&retained)return inspection;
    if(!retained)
    {
        if(inspection.value("LiveGuestThawWitnessAvailable",false))
        {
            auto path=CheckpointArtifacts::Canonical(winrt::to_string(m_ConfigurationFilePath));
            auto directories=CheckpointArtifacts::PinAncestors(path);
            winrt::handle configPin(::CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(configPin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            auto current=ReadThawWitnessConfiguration(configPin.get());
            auto configuration=DeserializeConfiguration(current);
            CheckpointCatalogStore store(path,CheckpointCatalogStore::OpenMode::Existing);
            auto catalog=store.Read();auto pending=store.ReadOperation();
            if(!catalog.Exists||!pending.Exists||pending.Value.at("Id")!=inspection.at("OperationId")||
                !MatchNativeProductionThawCatalog(pending.Value,catalog.Value,revision))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto witness=ReadNativeProductionThawWitness(pending.Value);
            if(!witness||witness->SourceEpoch!=CanonicalNativeCheckpointId(expectedEpoch)||
                witness->Configuration!=current||!configuration.SaveStateFile.empty()||
                (m_VirtualMachineRunning&&CanonicalNativeCheckpointId(m_VirtualMachineGuid)!=witness->ContinuedEpoch))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto const& recorded=pending.Value.at("Payload");
            auto continuation=DeserializeConfiguration(recorded.at("AuthorizedContinuationContent").get<std::string>());
            if(continuation.SaveStateFile.empty())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            continuation.SaveStateFile.clear();
            if(SerializeConfiguration(continuation)!=SerializeConfiguration(configuration))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            // A read-only query of the exact continued VM; not a retry of
            // Save, Start, Pause, Resume, or even the guest's Thaw command.
            // If the native owner or short-lived receipt is gone, keep the
            // operation fenced; a stopped/expired guest is not evidence.
            auto unavailable=[&](winrt::hresult_error const& error)
            {
                inspection["LiveGuestThawWitnessState"]="Unavailable";
                inspection["LiveGuestThawWitnessHResult"]=static_cast<std::int32_t>(error.code());
                return inspection;
            };
            std::shared_ptr<NativeProductionSavedState> observationOwner;
            auto observation=ProductionThawObservation::NotObserved;
            try
            {
                observationOwner=NativeProductionSavedState::Create(configuration,witness->ContinuedEpoch);
                observationOwner->RequireOwnerState("Running");
                auto result=ObserveGuestCheckpointThaw(winrt::guid(witness->ContinuedEpoch),
                    witness->SourceEpoch,witness->Nonce);
                observation=ClassifyNativeProductionThawObservation(result,*witness);
            }
            catch(winrt::hresult_error const& error){return unavailable(error);}
            if(observation!=ProductionThawObservation::Observed)
            {
                ProjectNativeProductionThawObservation(inspection,observation);
                return inspection;
            }
            if(inspectOnly)
            {
                // An observation is not a durable receipt or a promise that
                // the owner will still be available on the next request.
                if(store.Read().Content!=catalog.Content||store.ReadOperation().Content!=pending.Content||
                    ::ReadAllTextFromUtf8TextFile(path)!=current)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                try{observationOwner->RequireOwnerState("Running");}
                catch(winrt::hresult_error const& error){return unavailable(error);}
                ProjectNativeProductionThawObservation(inspection,observation);
                return inspection;
            }
            CheckpointArtifactStore::Guard publication;
            if(store.Read().Content!=catalog.Content||::ReadAllTextFromUtf8TextFile(path)!=current)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto receipt=recorded;
            receipt.erase(NativeProductionThawWitnessKey);
            receipt["GuestThawConfirmed"]=true;
            receipt["ThawRuntimeEpoch"]=witness->ContinuedEpoch;
            receipt["ThawConfigurationContent"]=current;
            // This native read is bounded and uses no application callback
            // or checkpoint catalog lock. Do not publish if the observed
            // owner changed while we waited for the artifact policy guard.
            try{observationOwner->RequireOwnerState("Running");}
            catch(winrt::hresult_error const& error){return unavailable(error);}
            // Catalog revisions cannot change while this committed operation
            // remains pending. AdvanceOperation compares the exact prior
            // journal snapshot; it cannot overwrite another recovery.
            auto advanced=store.AdvanceOperation(pending,NativeProductionThawReceiptPhase,std::move(receipt));
            auto result=InspectLostHostProductionSave(advanced.Value,
                advanced.Value.at("Payload").at("SourceRuntimeEpoch").get<std::string>(),revision,&catalog.Value);
            result["LiveGuestThawWitnessState"]="Recorded";
            result["Started"]=false;
            return result;
        }
        if(inspectOnly)return inspection;
        if(!inspection.value("StoppedJournalReconcileAvailable",false))return inspection;
        HostedSystems::ParentMutationGuard stoppedHostedMutation(m_Configuration,m_ConfigurationFilePath);
        DynamicMemoryTransition StoppedMemoryTransition(*this, true);
        if(m_VirtualMachine||m_VirtualMachineRunning||m_VmMutex||m_PowerTransitionPending)
            throw winrt::hresult_error(E_PENDING,L"The continuation still has a runtime owner. Retain the protected journal.");
        auto const path=m_ConfigurationFilePath;
        auto current=::ReadAllTextFromUtf8TextFile(path);
        auto configuration=DeserializeConfiguration(current);
        HcsStoppedOwnership owner(configuration);
        CheckpointArtifactStore::Guard publication;
        CheckpointCatalogStore store(path);
        auto catalog=store.Read();auto pending=store.ReadOperation();
        auto recorded=inspection.at("OperationId");
        if(!catalog.Exists||catalog.Value.at("Revision")!=revision||!pending.Exists||
            pending.Value.at("Id")!=recorded||catalog.Value.at("LastOperationId")!=recorded)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto source=inspection.at("SourceRuntimeEpoch").get<std::string>();
        auto proof=InspectLostHostProductionSave(pending.Value,source,revision,&catalog.Value);
        auto const& receipt=pending.Value.at("Payload");
        auto base=pending.Value.at("BaseRevision").get<std::uint64_t>();
        if(!proof.at("StoppedJournalReconcileAvailable").get<bool>()||
            base==(std::numeric_limits<std::uint64_t>::max)()||revision!=base+1||
            receipt.at("ThawConfigurationContent")!=current||
            ::ReadAllTextFromUtf8TextFile(path)!=current||!configuration.SaveStateFile.empty()||
            CanonicalNativeCheckpointId(receipt.at("ThawRuntimeEpoch").get<std::string>())==CanonicalNativeCheckpointId(source))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto continuation=DeserializeConfiguration(receipt.at("AuthorizedContinuationContent").get<std::string>());
        if(continuation.SaveStateFile.empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        continuation.SaveStateFile.clear();
        if(SerializeConfiguration(continuation)!=SerializeConfiguration(configuration))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        store.CompleteOperation(pending);
        auto artifactsComplete=CompleteCheckpointArtifactPublication(path,pending);
        return {{"Version",1},{"Success",true},{"StoppedJournalReconciled",true},
            {"OriginalExecutionContinued",true},{"GuestThawConfirmed",true},{"NativeSaveSucceeded",true},
            {"CheckpointCreatedByReconcile",false},{"Started",false},{"FenceRequired",false},
            {"CatalogRevision",revision},{"ArtifactMaintenancePending",!artifactsComplete}};
    }
    HostedSystems::ParentMutationGuard hostedMutation(m_Configuration,m_ConfigurationFilePath);
    DynamicMemoryTransition MemoryTransition(*this, true);
    if(!exited)throw winrt::hresult_invalid_argument();
    auto save=m_PendingProductionState;auto context=save->Recovery;
    if(save->HasPendingOperation())return InspectPendingProductionSave(expectedEpoch,revision);
    auto status=save->TerminalResult();
    // All retries retain the original capabilities. No native cancel is inferred.
    if(!context->SourceReleased&&!context->Continued)
    {
        if(!context->TerminationSubmitted)
        {
        if(m_VirtualMachineGeneration!=context->Generation||m_VirtualMachineGuid!=save->SourceEpoch()||!m_VirtualMachine)
            throw winrt::hresult_error(E_PENDING,L"The retained source owner changed; preserve the recovery fence.");
        context->Journal->RequireRetainedSave(save->SourceEpoch(),save->Target());
        if(context->ResumeAttempted)
        {
            // A resume call can fail after execution already resumed. Never
            // issue a second resume on an unknown outcome; query that owner.
            save->RequireOwnerState("Running");m_VirtualMachinePaused=false;
            if(m_MirroredNetworking)m_MirroredNetworking->ResumeSynchronization();
            context->Continued=true;
        }
        if(!context->Continued)
        {
        save->RequirePausedOwner();
        if(FAILED(status))
        {
            if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=context->Before||m_PersistedConfigurationContent!=context->Before)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            // SaveStateTransaction left network detached and the exact source
            // paused when the native outcome was unknown. Restore that owner.
            CleanupFailedProductionSaveTarget();
            context->ResumeAttempted=true;
            m_PowerTransitionPending=false;
            try {SetPaused(false);context->Continued=true;m_PowerTransitionPending=true;}
            catch(...){m_PowerTransitionPending=true;throw;}
        }
        else
        {
            auto saved=DeserializeConfiguration(context->Before);
            saved.SaveStateFile=save->Target();
            auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(saved);
            auto current=::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath);
            if(current!=context->Before)
            {
                // A publication may have written bytes before its in-memory
                // adoption failed. Accept only the same source configuration
                // and the exact native RAM target, including relative spelling.
                auto actual=DeserializeConfiguration(current),source=DeserializeConfiguration(context->Before);
                source.SaveStateFile=actual.SaveStateFile;
                if(actual.SaveStateFile.empty()||SerializeConfiguration(source)!=SerializeConfiguration(actual)||
                    ::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(actual.SaveStateFile).c_str()).c_str(),
                        ::GetAbsolutePath(winrt::to_hstring(save->Target()).c_str()).c_str()))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                saved=actual;content=current;
            }
            if(current==context->Before)
            {
                CheckpointArtifactStore::Guard publication;
                RequireCheckpointConfigurationPublication(m_ConfigurationFilePath,saved,CheckpointArtifactWorkingDirectory());
                ::WriteAllTextToUtf8TextFile(m_ConfigurationFilePath,SerializeConfiguration(saved),&current);
            }
            m_Configuration=saved;m_PersistedConfigurationContent=content;
            context->Journal->SavedPublished(content);context->Published=true;
            context->TerminationAttempted=true;
            // Accepted is recorded only after native submission succeeds. A
            // rejected submission can be retried after a fresh exact-owner query.
            m_VirtualMachine->Terminate([context]{context->TerminationSubmitted=true;});
        }
        }
        }
        if(context->TerminationSubmitted)
        {
            auto wait=::WaitForSingleObject(context->Stopped->get(),5000);
            if(wait!=WAIT_OBJECT_0)throw winrt::hresult_error(E_PENDING,L"Saved publication is confirmed but the original owner has not confirmed exit. Retain RAM, journal and fence.");
            if(!context->StorageCaptureAttempted)context->Journal->SavedPublished(m_PersistedConfigurationContent);
            if(m_VirtualMachineGeneration!=context->Generation)throw winrt::hresult_error(E_PENDING);
            if(m_OwnsVmResources&&!AcceptExit(context->Generation))throw winrt::hresult_error(E_PENDING);
            ++m_VirtualMachineGeneration;context->SourceReleased=true;
            if(context->RemoveExitObserver){context->RemoveExitObserver();context->RemoveExitObserver={};}
            save->CloseExitedSourceHandles();
        }
    }
    if(context->SourceReleased&&!context->Continued)
    {
        if(context->RemoveExitObserver){context->RemoveExitObserver();context->RemoveExitObserver={};}
        save->CloseExitedSourceHandles();
        if(context->StorageCaptureAttempted)
        {
            auto recovered=NativeCheckpointCoordinator(m_ConfigurationFilePath).RecoverStopped({},context->CaptureSavedContent);
            auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(recovered.Configuration);
            if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=content)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            m_Configuration=recovered.Configuration;m_PersistedConfigurationContent=content;
        }
        context->ContinuationContent=m_PersistedConfigurationContent;
        context->Journal->PrepareOriginalContinuation(context->ContinuationContent);
        if(m_Configuration.SaveStateFile.empty())
            throw winrt::hresult_error(E_PENDING,L"Authoritative continuation RAM is unavailable. Cold boot is refused.");
        Start(exited,{},RuntimeStartReason::CheckpointContinuation);context->Continued=true;m_PowerTransitionPending=true;
    }
    if(!context->Thawed)
    {
        if(!m_VirtualMachineRunning)
            throw winrt::hresult_error(E_PENDING,L"Original execution is not confirmed; guest thaw was not attempted.");
        auto& lease=*context->Lease;
        if(context->SourceReleased&&context->Continued&&SUCCEEDED(status))
            context->Journal->TryRecordThawWitness(m_PersistedConfigurationContent,context->ContinuationContent,
                m_VirtualMachineGuid,lease.Nonce());
        ThawGuestCheckpoint(winrt::guid(m_VirtualMachineGuid),lease.OriginalEpoch(),lease.Nonce(),lease.Token());
        lease.AcceptThaw({{"Thawed",true}});context->Thawed=true;
    }
    auto thawEpoch=context->SourceReleased&&context->Continued&&SUCCEEDED(status)?
        ObserveProductionThawOwner(m_Configuration,m_VirtualMachineGuid):std::string();
    context->Journal->CompleteConfirmedThaw(m_PersistedConfigurationContent,context->ContinuationContent,thawEpoch);
    save->ConfirmReconciled();m_PendingProductionState.reset();m_PowerTransitionPending=false;
    return {{"Version",1},{"Success",true},{"OriginalExecutionContinued",true},{"GuestThawConfirmed",true},
        {"CheckpointCreatedByReconcile",false},{"NativeSaveSucceeded",SUCCEEDED(status)},{"FenceRequired",false}};
}

void NanaBox::VirtualMachineRuntime::CleanupFailedProductionSaveTarget()
{
    auto save=m_PendingProductionState;
    if(!save||!save->Recovery)throw winrt::hresult_illegal_method_call();
    if(save->Target().empty())return; // Freeze/preparation failed before a native target was delegated.
    auto context=save->Recovery;
    try
    {
        if(SUCCEEDED(save->TerminalResult())||context->SourceReleased||
            m_VirtualMachineGeneration!=context->Generation||m_VirtualMachineGuid!=save->SourceEpoch()||
            ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=context->Before||m_PersistedConfigurationContent!=context->Before||
            m_CheckpointArtifactRuntimeLease.empty())
            throw winrt::hresult_error(E_PENDING,L"The failed target cleanup has no exact paused-source configuration and runtime lease proof.");
        std::optional<CheckpointArtifactStore::Guard> publication;
        CompleteFailedProductionSaveCleanup(*context,
            [&]{save->RequirePausedOwner();},
            [&]
            {
                // Keep one global publication guard through identity check,
                // deletion and lease commit, so another owner cannot adopt it.
                publication.emplace();
                if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=context->Before)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                CheckpointArtifactRegistry().UpdateFailedSaveReference(m_CheckpointArtifactRuntimeLease,
                    save->SourceEpoch(),save->TargetBackingIdentity(),false,
                    context->TargetDeleted&&context->TargetReferenceVerified);
            },
            [&]{save->DeleteFailedTarget();},
            [&]{CheckpointArtifactRegistry().UpdateFailedSaveReference(m_CheckpointArtifactRuntimeLease,
                save->SourceEpoch(),save->TargetBackingIdentity(),true);});
        context->TargetCleanupResult=S_OK;
    }
    catch(...)
    {
        context->TargetCleanupResult=Mile::WinRT::ToHResultError().code();
        m_PowerTransitionPending=true;throw;
    }
}
