#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsHostedParentMutationGuard.h"
#include "NativeCheckpointCoordinator.h"
#include "NativeCheckpointGraph.h"
#include "Utils.h"
#include "CheckpointGuestLease.h"
#include "CheckpointStorageLocation.h"
#include "HcsConfigurationOptions.h"
#include "NativeCheckpointListing.h"
#include "CheckpointArtifactNative.h"
#include "NativeCheckpointProcessorRequirements.h"
#include "NativeCheckpointStateCapability.h"
#include "NativeCheckpointRecoveryPolicy.h"
#include "NativeProductionSavedState.h"
#include <Mile.Helpers.h>
#include <algorithm>
#include <bcrypt.h>
#include <array>
#pragma comment(lib,"bcrypt.lib")
#include <chrono>
#include <exception>
#include <thread>
#include <mutex>
#include <condition_variable>
#include "HcsNamespaceApi.h"

namespace
{
    // This is failure containment, not a cancellation mechanism or a hard real-
    // time guarantee. A successful production result still requires fresh guest
    // freeze evidence after every pivot and after the complete multi-disk cut.
    class OnlineCheckpointDeadlineGuard
    {
        using Clock=std::chrono::steady_clock;
        NanaBox::HcsSystem System;
        NanaBox::HcsOperation PauseOperation,TerminateOperation;
        std::mutex Gate;std::condition_variable Wake;std::thread Worker;
        Clock::time_point At{};bool Armed=false,Done=false,Fired=false;
        bool Paused=false,Terminated=false;
        static HRESULT Observe(HCS_OPERATION operation,DWORD timeout)noexcept
        {
            PWSTR result=nullptr;auto status=::HcsWaitForOperationResult(operation,timeout,&result);
            if(result)::LocalFree(result);return status;
        }
        void Run()noexcept
        {
            {
                std::unique_lock lock(Gate);
                for(;;)
                {
                    if(Done)return;
                    if(!Armed){Wake.wait(lock);continue;}
                    if(Clock::now()<At){Wake.wait_until(lock,At);continue;}
                    Fired=true;break;
                }
            }
            // Independent operations and an independently opened, epoch-checked
            // system handle are retained until every accepted request is terminal.
            // A wait timeout never closes an in-flight operation or claims that
            // the concurrent attachment modification has been cancelled.
            auto pause=::HcsPauseComputeSystem(System.get(),PauseOperation.get(),nullptr);
            PauseAccepted=SUCCEEDED(pause);
            if(PauseAccepted)
            {
                pause=Observe(PauseOperation.get(),1500);
                if(SUCCEEDED(pause)){Paused=true;return;}
            }
            auto terminate=::HcsTerminateComputeSystem(System.get(),TerminateOperation.get(),nullptr);
            if(SUCCEEDED(terminate))Terminated=SUCCEEDED(Observe(TerminateOperation.get(),INFINITE));
            // Observe again even if the bounded wait returned a terminal error;
            // repeat observation is safe, abandoning a pending pause is not.
            // HcsPauseComputeSystem returning failure did not accept a request.
            if(PauseAccepted) (void)Observe(PauseOperation.get(),INFINITE);
        }
        bool PauseAccepted=false;
    public:
        OnlineCheckpointDeadlineGuard(std::string const& kernelName,std::string const& namespaceId,
            std::string const& owner,std::string const& epoch)
        {
            winrt::check_hresult(NanaBox::HcsNamespaceApi::Instance().Open(namespaceId,kernelName,System.put()));
            NanaBox::HcsOperation query(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(query.get());
            winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(),query.get(),nullptr));
            PWSTR raw=nullptr;auto status=::HcsWaitForOperationResult(query.get(),INFINITE,&raw);
            std::wstring content=raw?raw:L"";if(raw)::LocalFree(raw);winrt::check_hresult(status);
            auto properties=nlohmann::json::parse(winrt::to_string(content));
            if(properties.at("Owner").get<std::string>()!=owner||
                NanaBox::CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=NanaBox::CanonicalNativeCheckpointId(epoch))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint deadline guard opened a different runtime owner.");
            PauseOperation.attach(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(PauseOperation.get());
            TerminateOperation.attach(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(TerminateOperation.get());
            Worker=std::thread([this]{Run();});
        }
        ~OnlineCheckpointDeadlineGuard(){StopAndJoin();}
        OnlineCheckpointDeadlineGuard(OnlineCheckpointDeadlineGuard const&)=delete;
        OnlineCheckpointDeadlineGuard& operator=(OnlineCheckpointDeadlineGuard const&)=delete;
        void Update(Clock::time_point deadline)
        {
            std::lock_guard lock(Gate);if(Fired||Done)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            auto next=deadline-std::chrono::seconds(3);if(!Armed||next<At)At=next;
            Armed=true;Wake.notify_one();
        }
        void RequireSafe()
        {
            std::lock_guard lock(Gate);
            if(Fired||(Armed&&Clock::now()>=At))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                L"The online checkpoint reached its host safety deadline.");
        }
        void FinishCut()
        {
            {std::lock_guard lock(Gate);if(Fired||(Armed&&Clock::now()>=At))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));Done=true;Wake.notify_one();}
            if(Worker.joinable())Worker.join();
        }
        void StopAndJoin()noexcept
        {
            {std::lock_guard lock(Gate);Done=true;Wake.notify_one();}
            if(Worker.joinable())Worker.join();
        }
        bool PauseConfirmed()const noexcept{return Paused;}
        bool TerminationConfirmed()const noexcept{return Terminated;}
    };
}

struct NanaBox::VirtualMachineRuntime::OnlineCheckpointThaw
{
    std::string OperationId, Epoch, Content;
    std::uint64_t Generation, Revision;
    std::unique_ptr<CheckpointGuestLease> Lease;
    bool Acknowledged = false;
};

nlohmann::json NanaBox::VirtualMachineRuntime::RetryOnlineCheckpointThaw(
    std::string const& expectedEpoch, std::uint64_t expectedRevision)
{
    auto pending = this->m_OnlineCheckpointThaw;
    auto ownerMatches = [&]()
    {
        return pending && this->m_VirtualMachine && this->m_VirtualMachineRunning &&
            !this->m_VirtualMachinePaused && !this->m_PowerTransitionPending &&
            this->m_VirtualMachineGuid == pending->Epoch &&
            this->m_VirtualMachineGeneration == pending->Generation &&
            this->m_PersistedConfigurationContent == pending->Content;
    };
    if (!ownerMatches())
        throw winrt::hresult_error(E_PENDING,
            L"The original running owner cannot confirm guest thaw. Preserve the journal and use stopped recovery only after releasing the VM.");
    if (CanonicalNativeCheckpointId(pending->Epoch) != expectedEpoch || pending->Revision != expectedRevision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The online checkpoint or runtime changed; refresh before retrying guest thaw.");
    auto catalog = NativeCheckpointCoordinator(this->m_ConfigurationFilePath).FinishRunningProductionThaw(
        pending->OperationId, pending->Epoch, pending->Generation, pending->Revision, pending->Content,
        [&]()
        {
            if (!ownerMatches()) throw winrt::hresult_error(E_CHANGED_STATE);
            if (!pending->Acknowledged)
            {
                auto const& lease = *pending->Lease;
                ThawGuestCheckpoint(winrt::guid(pending->Epoch), lease.OriginalEpoch(), lease.Nonce(), lease.Token());
                pending->Lease->AcceptThaw({{"Thawed", true}});
                pending->Acknowledged = true;
                pending->Lease.reset();
            }
            if (!ownerMatches()) throw winrt::hresult_error(E_CHANGED_STATE);
        });
    this->m_OnlineCheckpointThaw.reset();
    return catalog;
}

nlohmann::json NanaBox::VirtualMachineRuntime::ListNativeCheckpoints() const
{
    auto catalog=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List();
    // The journal may already be safely retired before continuation startup or
    // thaw fails. Keep the process-only recovery capability discoverable.
    if(m_PendingProductionState&&m_PendingProductionState->Recovery&&catalog.at("PendingOperation").is_null())
    {
        auto const& context=m_PendingProductionState->Recovery;
        catalog["PendingOperation"]={{"Id",context->Journal->Id()},{"Kind","Create"},
            {"Phase","AwaitingOriginalGuestThaw"},{"BaseRevision",catalog.at("Revision")},
            {"Payload",{{"ContinuationCapture",true},{"NativeSavePending",true},
                {"SourceRuntimeEpoch",m_PendingProductionState->SourceEpoch()}}}};
    }
    if (auto& operation = catalog.at("PendingOperation"); operation.is_object())
    {
        // This bit is a bounded management projection, not durable authority.
        auto const& pending = this->m_OnlineCheckpointThaw;
        auto const& phase = operation.at("Phase");
        auto& payload = operation.at("Payload");
        if (phase == NativeOnlineThawPendingPhase || phase == NativeOnlineThawRecordedPhase)
            payload["OnlineThawRetryAvailable"] = pending &&
            this->m_VirtualMachine && this->m_VirtualMachineRunning &&
            !this->m_VirtualMachinePaused && !this->m_PowerTransitionPending &&
            this->m_VirtualMachineGuid == pending->Epoch &&
            this->m_VirtualMachineGeneration == pending->Generation &&
            pending->Revision == catalog.at("Revision").get<std::uint64_t>() &&
            operation.at("Id") == pending->OperationId &&
            this->m_PersistedConfigurationContent == pending->Content &&
            ClassifyNativeOnlineThaw(catalog, operation,
                ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath), pending->OperationId,
                pending->Epoch, pending->Generation) != NativeOnlineThawState::Conflict;
    }
    auto configurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    auto configuration=DeserializeConfiguration(configurationContent);
    auto const& captureConfiguration=this->m_VirtualMachineRunning?this->m_Configuration:configuration;
    bool continuation=captureConfiguration.Gpu.AssignmentMode==GpuAssignmentMode::Disabled&&captureConfiguration.AdditionalHcsSettings.empty()&&captureConfiguration.VirtualPci.Devices.empty();
    for(auto const& disk:captureConfiguration.ScsiDevices)if(disk.Type==ScsiDeviceType::PhysicalDevice)continuation=false;
    // This is eligibility for the current online runtime, not a promise about
    // an inactive VM or configuration changes that have not been applied.
    bool runtimeEligible=this->m_VirtualMachineRunning&&!this->m_PowerTransitionPending&&
        configurationContent==this->m_PersistedConfigurationContent&&SameRunningHcsCreationOptions(this->m_Configuration,configuration);
    catalog["RuntimeRunning"]=this->m_VirtualMachineRunning;
    // Standard uses the existing SavedState policy even while paused. Host
    // eligibility is not a guarantee that a subsequent HCS save is accepted.
    catalog["OnlineStandardStateSupported"]=runtimeEligible&&continuation;
    bool online=runtimeEligible&&!this->m_VirtualMachinePaused;
    catalog["OnlineProductionStateSupported"]=online&&captureConfiguration.AdditionalHcsSettings.empty()&&(SupportsNativeOnlineProductionStateCapture(captureConfiguration)||
        SupportsNativeProductionContinuationCapture(continuation,this->m_VirtualMachinePaused));
    catalog["Policy"]=SerializeCheckpointPolicy(configuration.HasCheckpointSettings?configuration.CheckpointSettings:CheckpointPolicy{});return catalog;
}

nlohmann::json NanaBox::VirtualMachineRuntime::CaptureNativeCheckpoint(std::string const& name,
    CheckpointPolicy const& policy,ExitCallback exited,std::function<void(char const*)> progress,std::optional<std::uint64_t> revision)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if(this->m_PowerTransitionPending)throw winrt::hresult_error(E_PENDING,L"The VM is changing power state.");
    bool running=this->m_VirtualMachineRunning,paused=this->m_VirtualMachinePaused;
    if(running&&!SameRunningHcsCreationOptions(this->m_Configuration,DeserializeConfiguration(
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath))))
        throw winrt::hresult_illegal_method_call(L"Apply pending HCS creation options by a full shutdown and startup before capturing running execution state.");
    if(running&&::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath)!=this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before capturing the running VM.");
    // HCS ToFile provides temporary continuation RAM. Guest production
    // consistency is separately confirmed over the existing AF_HV service.
    CheckpointCaptureCapabilities capabilities;
    capabilities.SavedState=this->m_Configuration.VirtualPci.Devices.empty()&&this->m_Configuration.Gpu.AssignmentMode==GpuAssignmentMode::Disabled&&
        this->m_Configuration.AdditionalHcsSettings.empty();
    for(auto const& disk:this->m_Configuration.ScsiDevices)
        if(disk.Type==ScsiDeviceType::PhysicalDevice)capabilities.SavedState=false;
    if(name.empty()||name.size()>4096||name.find('\0')!=std::string::npos)
        throw winrt::hresult_invalid_argument(L"Enter a valid checkpoint name.");
    NativeCheckpointCoordinator coordinator(this->m_ConfigurationFilePath);
    if(revision&&coordinator.List().at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    if(!coordinator.List().at("PendingOperation").is_null())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint journal before capturing another checkpoint.");
    CheckpointCatalogStore metadata(this->m_ConfigurationFilePath);
    CheckpointStorageLocation storage(this->m_ConfigurationFilePath,policy.Location,metadata.Directory());
    std::string guestKind;
    if(running&&!paused&&this->m_Configuration.AdditionalHcsSettings.empty()&&policy.Mode==CheckpointMode::Production&&
        (SupportsNativeOnlineProductionStateCapture(this->m_Configuration)||SupportsNativeProductionContinuationCapture(capabilities.SavedState,paused)))
    {
        try
        {
            auto available=QueryGuestCheckpointQuiesce(winrt::guid(this->m_VirtualMachineGuid));
            auto kind=available.at("Kind").get<std::string>();
            if(available.at("Supported").is_boolean()&&available.at("Supported").get<bool>()&&
                available.at("Enabled").is_boolean()&&available.at("Enabled").get<bool>()&&
                available.at("RecoveryConfirmed").is_boolean()&&available.at("RecoveryConfirmed").get<bool>()&&
                (kind=="LinuxFilesystemFreeze"||kind=="WindowsVssFreeze"))
            {capabilities.ProductionQuiescing=true;guestKind=std::move(kind);}
        }
        catch(...){if(!policy.FallbackToStandard)throw;}
    }
    if(running&&policy.Mode==CheckpointMode::Production&&!policy.FallbackToStandard&&
        !SupportsNativeProductionContinuationCapture(capabilities.SavedState,paused))
        RequireNativeOnlineProductionStateCapture(this->m_Configuration);
    auto plan=PlanCheckpointCapture(policy,running,capabilities);
    if(running&&plan.QuiesceGuest&&!SupportsNativeOnlineProductionStateCapture(this->m_Configuration))
        return CaptureProductionCheckpointWithContinuation(name,policy,guestKind,std::move(exited),std::move(progress),revision);
    if(running&&plan.CaptureMemory&&!exited)throw winrt::hresult_invalid_argument(L"Recreated runtime exit handling is required.");
    if(running&&plan.CaptureMemory)
    {
        auto StateMemory = SavedStateMemoryMiB();
        if(StateMemory>UINT64_MAX/(1024ull*1024))throw winrt::hresult_invalid_argument();
        // Saving continuation RAM follows immediately after production freeze.
        // Fail for insufficient space before asking the guest to quiesce.
        RequireCheckpointAvailableSpace(::GetAbsolutePath(L"NanaBox.CheckpointSpaceProbe.vmrs"),StateMemory*1024ull*1024);
    }
    std::unique_ptr<CheckpointGuestLease> lease;
    std::unique_ptr<OnlineCheckpointDeadlineGuard> deadlineGuard;
    bool thawRequired=false,unsafeOnlinePivot=false;
    auto thaw=[&]()
    {
        if(!thawRequired||!lease||lease->Token().empty())return;
        if(!this->m_VirtualMachineRunning||this->m_PowerTransitionPending)
            throw winrt::hresult_illegal_method_call(L"Restore the original saved guest before confirming its checkpoint thaw.");
        if(this->m_VirtualMachinePaused)this->SetPaused(false);
        // Transport uses the newly owned runtime, while lease identity remains
        // bound to the original epoch and nonce. It is never silently rebound.
        ThawGuestCheckpoint(winrt::guid(this->m_VirtualMachineGuid),lease->OriginalEpoch(),lease->Nonce(),lease->Token());
        lease->AcceptThaw({{"Thawed",true}});thawRequired=false;
    };
    auto finallyThaw=Mile::ScopeExitTaskHandler([&]()
    {
        // Failure is already reported to the caller. Make a final recovery
        // attempt when CPUs are available; the guest watchdog remains active
        // when an incomplete save prevents a round trip.
        if(!unsafeOnlinePivot&&thawRequired&&this->m_VirtualMachineRunning&&!this->m_PowerTransitionPending)try{thaw();}catch(...){}
    });
    auto freezeGuest=[&]()
    {
        std::array<UCHAR,32> random{};
        winrt::check_hresult(HRESULT_FROM_NT(::BCryptGenRandom(nullptr,random.data(),static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)));
        constexpr char hex[]="0123456789abcdef";std::string nonce;
        for(auto byte:random){nonce+=hex[byte>>4];nonce+=hex[byte&15];}
        auto epoch=this->m_VirtualMachineGuid;
        if(epoch.size()==38&&epoch.front()=='{'&&epoch.back()=='}')epoch=epoch.substr(1,36);
        for(auto& c:epoch)if(c>='A'&&c<='F')c=static_cast<char>(c+'a'-'A');
        lease=std::make_unique<CheckpointGuestLease>(epoch,nonce,guestKind);
        auto response=FreezeGuestCheckpoint(winrt::guid(this->m_VirtualMachineGuid),epoch,nonce,guestKind);
        thawRequired=true;lease->AcceptFreeze(response,std::chrono::steady_clock::now());
        auto checkStarted=std::chrono::steady_clock::now();
        lease->AcceptActiveStatus(CheckGuestCheckpointLease(winrt::guid(this->m_VirtualMachineGuid),epoch,nonce,lease->Token()),checkStarted);
        lease->RequireCutBudget();
        if(deadlineGuard)deadlineGuard->Update(lease->Deadline());
    };
    if(running&&plan.QuiesceGuest)
    {
        if(progress)progress("Preparing online production checkpoint disks");
        auto generation=this->m_VirtualMachineGeneration;
        deadlineGuard=std::make_unique<OnlineCheckpointDeadlineGuard>(
            this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name),
            this->m_Configuration.HcsIdentity.NamespaceId,this->m_Configuration.Name,this->m_VirtualMachineGuid);
        auto verifyOwner=[&]()
        {
            if(!this->m_VirtualMachineRunning||this->m_VirtualMachinePaused||this->m_PowerTransitionPending||
                !this->m_VirtualMachine||this->m_VirtualMachineGeneration!=generation)
                throw winrt::hresult_illegal_method_call(L"The online checkpoint runtime owner changed.");
            deadlineGuard->RequireSafe();lease->RequireCutBudget();
            auto callStarted=std::chrono::steady_clock::now();
            lease->AcceptActiveStatus(CheckGuestCheckpointLease(winrt::guid(this->m_VirtualMachineGuid),
                lease->OriginalEpoch(),lease->Nonce(),lease->Token()),callStarted);
            deadlineGuard->Update(lease->Deadline());deadlineGuard->RequireSafe();
        };
        NativeCheckpointResult online;
        try
        {
            online=coordinator.CaptureRunningProduction(name,policy,this->m_PersistedConfigurationContent,
                this->m_VirtualMachineGuid,generation,freezeGuest,
                [&](ScsiDeviceConfiguration const& disk, std::function<void()> const& beforeSubmit,
                    std::function<void()> const& onSuccess)
                {
                    ComputeSystemUpdateScsiDevice(this->m_VirtualMachine,disk,
                        [&]
                        {
                            deadlineGuard->RequireSafe();
                            lease->RequireCutBudget();
                            beforeSubmit();
                            unsafeOnlinePivot=true;
                            // The protected write may consume the remaining
                            // lease. Refuse submission if its local deadline
                            // is now exhausted; retain Attempted conservatively.
                            deadlineGuard->RequireSafe();
                            lease->RequireCutBudget();
                            this->m_OnlineScsiPivotEvidence.Begin(generation);
                        },onSuccess);
                },verifyOwner,[&]{deadlineGuard->FinishCut();},revision);
            // Publication is durable before any guest is allowed to thaw.
            auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(online.Configuration);
            if(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath)!=content)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            this->m_Configuration=online.Configuration;this->m_PersistedConfigurationContent=std::move(content);
            this->m_OnlineScsiPivotEvidence.AcceptPublication(generation);
            this->m_OnlineCheckpointThaw = std::make_shared<OnlineCheckpointThaw>(OnlineCheckpointThaw{
                online.Catalog.at("LastOperationId").get<std::string>(), this->m_VirtualMachineGuid,
                this->m_PersistedConfigurationContent, generation,
                online.Catalog.at("Revision").get<std::uint64_t>(), std::move(lease)});
            // The live context retains the original capability for a bounded
            // exact replay or metadata retry. Do not unwind it in finallyThaw.
            unsafeOnlinePivot = false;
            thawRequired = false;
            online.Catalog = RetryOnlineCheckpointThaw(
                CanonicalNativeCheckpointId(this->m_VirtualMachineGuid),
                this->m_OnlineCheckpointThaw->Revision);
        }
        catch(...)
        {
            deadlineGuard->StopAndJoin();
            if(deadlineGuard->PauseConfirmed())
            {
                this->m_VirtualMachinePaused=true;
                // Preserve the original capture error if presentation or mirror
                // bookkeeping fails while adopting independently confirmed pause.
                try{if(this->m_MirroredNetworking)this->m_MirroredNetworking->PauseSynchronization();}catch(...){}
                try{this->m_Presence.Publish(this->m_ConfigurationFilePath,this->m_Configuration.Name,this->m_VirtualMachineGuid,"Paused");}catch(...){}
            }
            if(deadlineGuard->TerminationConfirmed())this->m_PowerTransitionPending=true;
            if(unsafeOnlinePivot)
            {
                // The saved configuration may still describe the pre-pivot
                // attachments. Do not advertise them as acknowledged for this owner.
                if(this->m_OnlineScsiPivotEvidence.AppliesTo(generation))
                    this->m_OnlineScsiPivotEvidence.RecordUnverified(generation);
                // HCS can fail after accepting a modification. Never roll back
                // a potentially writable child, or guess which attachment won.
                // Best-effort pause contains failure; it cannot guarantee that
                // the guest watchdog has not already thawed. Retain the journal
                // without publishing any consistency claim or guessing a disk.
                try{if(this->m_VirtualMachineRunning&&!this->m_VirtualMachinePaused&&!this->m_PowerTransitionPending)this->SetPaused(true);}catch(...)
                {try{this->ForcePowerOff();}catch(...){}}
            }
            throw;
        }
        return {{"Success",true},{"Id",online.Id},{"RequestedMode","Production"},{"ActualMode","Production"},
            {"FellBackToStandard",false},{"CapturedMemory",false},{"GuestQuiesced",true},
            {"ArtifactMaintenancePending",online.Catalog.value("ArtifactMaintenancePending",false)},
            {"Catalog",std::move(online.Catalog)}};
    }
    if(running)
    {
        if(progress)progress("Saving execution state for checkpoint");
        auto generation=this->m_VirtualMachineGeneration;
        auto stopped=std::make_shared<winrt::handle>(::CreateEventW(nullptr,TRUE,FALSE,nullptr));
        winrt::check_pointer(stopped->get());
        auto instance=this->m_VirtualMachine;
        auto event=instance->SystemExited.add([stopped](auto const&){::SetEvent(stopped->get());});
        struct RemoveEvent
        {
            winrt::com_ptr<ComputeSystem> Instance;decltype(event) Token;
            ~RemoveEvent(){if(Instance)try{Instance->SystemExited.remove(Token);}catch(...){}}
        } remove{instance,event};
        this->SaveAndStop();
        auto wait=::WaitForSingleObject(stopped->get(),30000);
        if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Checkpoint save has not confirmed VM exit. Do not start another owner.");
        if(wait!=WAIT_OBJECT_0)winrt::throw_last_error();
        if(!this->AcceptExit(generation))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY),L"Runtime generation changed during capture.");
        // Invalidate a queued frontend exit notification from the old HCS
        // system before allowing the next runtime to own endpoints and handles.
        ++this->m_VirtualMachineGeneration;
        instance=nullptr;remove.Instance=nullptr;
    }
    auto actual=policy;actual.Mode=plan.ActualMode;
    // SaveAndStop publishes its continuation file into the owner's cached
    // configuration. Do not replace this expected input with an external read.
    auto captureConfiguration=running?this->m_PersistedConfigurationContent:
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    auto captureOwner=DeserializeConfiguration(captureConfiguration).Name;
    auto adopt=[&](NativeCheckpointResult const& value)
    {
        auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(value.Configuration);
        if(value.Configuration.Name!=captureOwner||
            (!this->m_LockedVmName.empty()&&(value.Configuration.HcsIdentity.KernelName(value.Configuration.Name)!=this->m_LockedVmName||
                !SameHcsNamespaceIdentity(value.Configuration.HcsIdentity,this->m_LockedHcsIdentity)))||
            ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath)!=content)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The checkpoint configuration changed before saved-runtime continuation.");
        this->m_Configuration=value.Configuration;
        this->m_PersistedConfigurationContent=std::move(content);
    };
    NativeCheckpointResult result;
    try
    {
        if(progress)progress("Creating checkpoint disk children");
        result=coordinator.CaptureStopped(name,actual,plan.QuiesceGuest?NativeCheckpointConsistency::GuestQuiesced:
            running?NativeCheckpointConsistency::SavedExecutionState:NativeCheckpointConsistency::Offline,revision,captureConfiguration);
        adopt(result);
    }
    catch(...)
    {
        auto failure=std::current_exception();
        auto captureError=Mile::WinRT::ToHResultError();
        if(running)
        {
            try
            {
                // Reconcile any interrupted storage transaction first. Never
                // bypass a pending journal or fall back to cold boot merely
                // to make failed capture look like successful continuation.
                auto recovered=coordinator.RecoverStopped({},captureConfiguration);
                if(recovered.Configuration.SaveStateFile.empty())
                    throw winrt::hresult_illegal_method_call(L"No saved execution state is available for continuation.");
                adopt(recovered);
                // A failing presentation callback must not block recovery.
                this->Start(exited,{},RuntimeStartReason::CheckpointContinuation);
                thaw();
                if(paused)this->SetPaused(true);
            }
            catch(...)
            {
                auto recoveryError=Mile::WinRT::ToHResultError();
                throw winrt::hresult_error(captureError.code(),winrt::hstring(
                    std::wstring(captureError.message().c_str())+
                    L"\nThe previous runtime state could not be fully restored. Inspect the pending checkpoint journal and VM state before retrying.\n"+
                    recoveryError.message().c_str()));
            }
        }
        std::rethrow_exception(failure);
    }
    if(running)
    {
        if(progress)progress("Restoring execution after checkpoint");
        this->Start(std::move(exited),progress,RuntimeStartReason::CheckpointContinuation);
        thaw();
        if(paused)this->SetPaused(true);
    }
    return {{"Success",true},{"Id",result.Id},{"RequestedMode",CheckpointModeName(plan.RequestedMode)},
        {"ActualMode",CheckpointModeName(plan.ActualMode)},{"FellBackToStandard",plan.FellBackToStandard},
        {"CapturedMemory",plan.CaptureMemory},{"GuestQuiesced",plan.QuiesceGuest},
        {"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::RestoreNativeCheckpoint(std::string const& id,std::optional<std::uint64_t> revision)
{
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before restoring a checkpoint.");
    auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RestoreStopped(id,revision);
    this->m_Configuration=std::move(result.Configuration);
    this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    return {{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},{"Started",false}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::RemoveNativeCheckpointLeaf(std::string const& id,std::optional<std::uint64_t> revision)
{
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before merging checkpoint disks.");
    auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RemoveCurrentLeafStopped(id,revision);
    this->m_Configuration=std::move(result.Configuration);
    this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    return {{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},{"DetachedFilesRetained",true}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteNativeCheckpointRequest(nlohmann::json const& value,
    ExitCallback exited,std::function<void(char const*)> progress)
{
    RequireNoVirtualPciTransition();
    auto request=ParseNativeCheckpointRequest(value);
    auto summary=[](nlohmann::json result)
    {
        if(result.contains("Catalog")){result["CatalogRevision"]=result.at("Catalog").at("Revision");result.erase("Catalog");}
        result["Version"]=1;return result;
    };
    if(request.Action==NativeCheckpointAction::List)
    {
        auto catalog=this->ListNativeCheckpoints();
        std::optional<std::string> deletionConfig;
        if(IsNativeStoppedDeletionJournal(catalog.at("PendingOperation")))
            deletionConfig=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        auto result=BuildNativeCheckpointManagementPage(catalog,request.Offset,request.ListingRevision,
            deletionConfig?&*deletionConfig:nullptr);
        result["Instance"]=nullptr;
        if(this->m_VirtualMachineRunning)
        {
            FILETIME created{},exit{},kernel{},user{};winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exit,&kernel,&user));
            result["Instance"]={{"RuntimeId",this->m_VirtualMachineGuid},{"Generation",this->m_VirtualMachineGeneration},
                {"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime}};
        }
        return result;
    }
    if(request.Action==NativeCheckpointAction::InspectPendingProductionSave)
        return ReconcilePendingProductionSave(request.ExpectedRuntimeEpoch,request.ExpectedRevision,{}, /*inspectOnly=*/true);
    if(request.Action==NativeCheckpointAction::InspectRestorePreflight)
    {
        CheckpointCatalogStore store(m_ConfigurationFilePath,CheckpointCatalogStore::OpenMode::Existing);
        auto catalog=store.Read();
        if(!catalog.Exists||catalog.Value.at("Revision")!=request.ExpectedRevision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto pending=store.ReadOperation();
        auto currentBytes=::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath);
        auto current=DeserializeConfiguration(currentBytes);
        auto const& entries=catalog.Value.at("Checkpoints");
        auto record=std::find_if(entries.begin(),entries.end(),[&](nlohmann::json const& entry)
        {return CanonicalNativeCheckpointId(entry.at("Id").get<std::string>())==request.Id;});
        if(record==entries.end())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        auto saved=DeserializeConfiguration(record->at("Configuration").dump());
        auto sameVm=SameHcsNamespaceIdentity(saved.HcsIdentity,current.HcsIdentity)&&
            saved.HcsIdentity.KernelName(saved.Name)==current.HcsIdentity.KernelName(current.Name);
        auto result=BuildNativeCheckpointRestorePreflight(request.Id,request.ExpectedRevision,*record,saved,current,
            sameVm,static_cast<bool>(m_VirtualMachine)||m_VirtualMachineRunning||static_cast<bool>(m_VmMutex)||m_PowerTransitionPending,
            pending.Exists||(m_PendingProductionState&&m_PendingProductionState->Recovery));
        auto after=store.ReadOperation();
        if(after.Exists!=pending.Exists||after.Content!=pending.Content||store.Read().Content!=catalog.Content||
            ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=currentBytes)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return result;
    }
    // A stopped service request constructs a fresh runtime without Start().
    // Load persisted identity/devices before the parent mutation guard uses them.
    // Preserve any existing runtime or recovery epoch configuration.
    if (!this->m_VirtualMachineRunning && !this->m_VirtualMachineGeneration)
    {
        auto content=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        auto configuration=DeserializeConfiguration(content);
        this->m_Configuration=std::move(configuration);
        this->m_PersistedConfigurationContent=std::move(content);
    }
    if(request.Action==NativeCheckpointAction::ReconcilePendingProductionSave)
        return ReconcilePendingProductionSave(request.ExpectedRuntimeEpoch,request.ExpectedRevision,std::move(exited));
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if (request.Action == NativeCheckpointAction::RetryOnlineThaw)
        return SummarizeNativeCheckpointRecoveryResult({{"Success", true}, {"GuestThawConfirmed", true},
            {"Catalog", RetryOnlineCheckpointThaw(request.ExpectedRuntimeEpoch, request.ExpectedRevision)}});
    if(m_PowerTransitionPending||(m_PendingProductionState&&m_PendingProductionState->Recovery))
        throw winrt::hresult_error(E_PENDING,L"Only listing and the original pending-save Inspect/Reconcile actions are available during this recovery fence.");
    if(request.Action==NativeCheckpointAction::Create)
    {
        auto configuration=DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath));
        if(configuration.HasCheckpointSettings&&!configuration.CheckpointSettings.Enabled)
            throw winrt::hresult_access_denied(L"Checkpoint creation is disabled in the saved VM policy.");
        auto policy=request.Policy;
        policy.Location=configuration.HasCheckpointSettings?configuration.CheckpointSettings.Location:std::string();
        policy.Automatic=false;
        return summary(this->CaptureNativeCheckpoint(request.Name,policy,std::move(exited),std::move(progress),request.ExpectedRevision));
    }
    if(request.Action==NativeCheckpointAction::InspectProcessorRequirements)
        return InspectNativeCheckpointProcessorRequirements(this->m_ConfigurationFilePath,request.Id,request.ExpectedRevision,request.SavedMemory);
    if(request.Action==NativeCheckpointAction::Restore)
        return summary(this->RestoreNativeCheckpoint(request.Id,request.ExpectedRevision));
    if (request.Action == NativeCheckpointAction::Rename)
    {
        std::optional<std::string> live;
        if (this->m_VirtualMachineRunning && this->m_VirtualMachine)
            live = this->m_PersistedConfigurationContent;
        auto changed = NativeCheckpointCoordinator(this->m_ConfigurationFilePath)
            .Rename(request.Id, request.Name, request.ExpectedRevision, live);
        return summary({{"Success", true}, {"Id", request.Id}, {"Name", request.Name},
            {"Catalog", std::move(changed.Value)}});
    }
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before maintaining checkpoints.");
    if(request.Action==NativeCheckpointAction::Recover)
    {
        auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RecoverStopped(request.ExpectedRevision);
        this->m_OnlineCheckpointThaw.reset();
        this->m_Configuration=std::move(result.Configuration);
        this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        return SummarizeNativeCheckpointRecoveryResult(
            {{"Success",true},{"Catalog",std::move(result.Catalog)},{"Started",false}});
    }
    if(request.Action==NativeCheckpointAction::DeleteGraph)
    {
        auto result=RemoveNativeCheckpointGraphStopped(this->m_ConfigurationFilePath,request.Id,
            request.IncludeDescendants,request.ExpectedRevision);
        auto raw=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        if(raw!=std::string("\xEF\xBB\xBF")+SerializeConfiguration(result.Configuration))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The published checkpoint graph configuration changed before adoption.");
        this->m_Configuration=std::move(result.Configuration);this->m_PersistedConfigurationContent=std::move(raw);
        return summary({{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},
            {"IncludeDescendants",request.IncludeDescendants},{"DetachedFilesRetained",true},{"Started",false}});
    }
    return summary(this->RemoveNativeCheckpointLeaf(request.Id,request.ExpectedRevision));
}
