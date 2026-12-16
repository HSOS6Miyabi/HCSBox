#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsHostedParentMutationGuard.h"
#include "Utils.h"
#include "PowerTransition.h"
#include "RuntimeControl.h"
#include "NetworkReconciliation.h"
#include "NetworkAttachmentPreparation.h"
#include "Plan9Reconciliation.h"
#include "ScsiReconciliation.h"
#include "NativeCheckpointCoordinator.h"
#include "HcsConfigurationOptions.h"
#include "VirtualPMemPreflight.h"
#include "VirtualPciNative.h"
#include "GpuPciSelection.h"
#include "CheckpointArtifactNative.h"
#include "CheckpointArtifactFile.h"
#include "HcsNamespaceApi.h"
#include "HcsStoppedOwnership.h"
#include "ColdStartInputs.h"
#include "RuntimeService.h"
#include "HcsLayerVmStorageScope.h"
#include "DisconnectedNetworkStore.h"
#include "HcsMigrationStartAdmission.h"
#include "NetworkDeviceAdmission.h"
#include "HcsWerReport.h"
#include "NativeProductionSavedState.h"
#include "WcowUtilityVmBinding.h"
#include "WcowParentPublicationNative.h"
#include "HcsDynamicMemory.h"
#include "GuestCacheReclaimController.h"
#include <map>
#include <Mile.Helpers.h>
#include <Shlwapi.h>
#include <algorithm>

NanaBox::VirtualMachineRuntime::DynamicMemoryTransition::DynamicMemoryTransition(
    VirtualMachineRuntime& Runtime, bool RequireSettled) : Runtime(Runtime)
{
    if (Runtime.m_DynamicMemory) Runtime.m_DynamicMemory->SetSuspended(true, RequireSettled);
    if (Runtime.m_CacheReclaim) Runtime.m_CacheReclaim->SetSuspended(true);
    ++Runtime.m_DynamicMemoryTransitions;
}

NanaBox::VirtualMachineRuntime::DynamicMemoryTransition::~DynamicMemoryTransition()
{
    --Runtime.m_DynamicMemoryTransitions;
    Runtime.RefreshDynamicMemoryState();
}

void NanaBox::VirtualMachineRuntime::RefreshDynamicMemoryState()
{
    auto suspended = m_DynamicMemoryTransitions || !m_VirtualMachineRunning || m_VirtualMachinePaused ||
        m_PowerTransitionPending || m_HcsTemplateTransition || m_HcsMigrationTransition ||
        (m_PendingProductionState && m_PendingProductionState->Recovery) || HasVirtualPciTransition();
    if (m_CacheReclaim) m_CacheReclaim->SetSuspended(suspended);
    if (m_DynamicMemory)
        m_DynamicMemory->SetSuspended(!m_Configuration.DynamicMemory.Enabled || m_DynamicMemoryTransitions || !m_VirtualMachineRunning ||
            m_VirtualMachinePaused || m_PowerTransitionPending || m_HcsTemplateTransition ||
            m_HcsMigrationTransition || (m_PendingProductionState && m_PendingProductionState->Recovery) || HasVirtualPciTransition());
}

nlohmann::json NanaBox::VirtualMachineRuntime::DynamicMemoryStatus() const
{
    if (m_DynamicMemory) return m_DynamicMemory->Status();
    return {{"Enabled", m_Configuration.DynamicMemory.Enabled},
        {"State", !m_Configuration.DynamicMemory.Enabled ? "Disabled" : m_VirtualMachineRunning ? "WorkerUnavailable" : "Stopped"}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::CacheReclaimStatus() const
{
    if (m_CacheReclaim) return m_CacheReclaim->Status();
    bool enabled = m_Configuration.AutoMemoryReclaim == AutoMemoryReclaimMode::DropCache;
    return {{"Enabled", enabled}, {"Mode", enabled ? "DropCache" : "Disabled"},
        {"State", !enabled ? "Disabled" : m_Configuration.GuestType != GuestType::Linux || m_Configuration.WcowUtilityVm.Configured
            ? "Unsupported" : m_VirtualMachineRunning ? "WaitingForGuest" : "Stopped"}};
}

std::uint64_t NanaBox::VirtualMachineRuntime::SavedStateMemoryMiB() const
{
    if (m_DynamicMemory) return (std::max)(m_Configuration.MemorySize, m_DynamicMemory->SaveSpaceBudgetMiB());
    return m_Configuration.DynamicMemory.Enabled ? m_Configuration.DynamicMemory.MaximumMiB : m_Configuration.MemorySize;
}

void NanaBox::VirtualMachineRuntime::Start(ExitCallback Exited, std::function<void(char const*)> Progress,
    RuntimeStartReason Reason, ColdStartAdmission const& VerifyColdStart)
{
    std::optional<std::string> coldContent;
    std::optional<VirtualMachineConfiguration> coldConfiguration;
    std::optional<HostedSystems::ParentMutationGuard> hostedMutation;
    std::unique_ptr<HcsStoppedOwnership> coldOwnership;
    std::unique_ptr<DelegatedColdStart::ColdStartInputs> coldInputs;
    if (VerifyColdStart)
    {
        RequireDelegatedColdStartHostInputsVerified();
        if (Reason != RuntimeStartReason::Normal || m_VirtualMachineRunning || m_VirtualMachine ||
            m_OwnsVmResources || m_VmMutex || m_VirtualMachineGeneration || m_PendingProductionState ||
            m_TerminationAccepted || HasVirtualPciTransition())
            throw winrt::hresult_illegal_method_call(L"Admission is only available to a fresh cold-start worker.");
        coldContent = ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath);
        coldConfiguration = NanaBox::DeserializeConfiguration(*coldContent);
        if (coldConfiguration->WcowUtilityVm.Configured || !coldConfiguration->SaveStateFile.empty() ||
            coldConfiguration->Name.empty())
            throw winrt::hresult_illegal_method_call(L"Admission cannot start a utility VM or resume saved execution.");
        // Match ordinary startup's parent-before-VM order. Existing mode
        // may neither initialize layer storage nor treat a missing catalog
        // as a successful check. Do not reacquire the parent under VM ownership.
        hostedMutation.emplace(*coldConfiguration, m_ConfigurationFilePath,
            HostedSystems::ParentMutationGuard::Admission::DelegatedColdStartOnly);
        coldOwnership = PinColdStartAdmission<HcsStoppedOwnership>(*coldConfiguration,
            [&]()
            {
                // No storage side effects during preflight; retain the actual
                // boot/state/VHD handles before consuming delegated authority.
                coldInputs=std::make_unique<DelegatedColdStart::ColdStartInputs>(*coldConfiguration,
                    HcsLayers::VmStorageScope::WorkingDirectory(),m_ConfigurationFilePath);
            },
            [&]() { VerifyColdStart(*coldContent,*coldConfiguration); });
    }
    DynamicMemoryTransition MemoryTransition(*this, true);
    if(m_TerminationAccepted)throw winrt::hresult_error(E_PENDING,L"Await the original accepted termination epoch exit before startup.");
    RequireNoVirtualPciTransition();
    if (!m_VirtualMachineRunning)
    {
        m_VirtualPciLive.reset();
        m_GuestToolMedia.reset();
        m_GuestToolStage.reset();
    }
    if(Reason==RuntimeStartReason::Normal&&m_PendingProductionState&&m_PendingProductionState->Recovery)
        throw winrt::hresult_error(E_PENDING,L"Reconcile the retained production save and confirm original guest thaw before normal startup.");
    // A new startup never inherits another VM epoch's report or grace timer.
    // Existing native callbacks retain their own old shared owner until close.
    this->m_WerReport.reset();
    auto Report = [&](char const* Stage) noexcept { if (Progress) try { Progress(Stage); } catch (...) {} };
    Report("Reading configuration");
    std::string ConfigurationFileContent = coldContent ? std::move(*coldContent) :
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);

    if(Reason==RuntimeStartReason::CheckpointContinuation&&
        ConfigurationFileContent!=this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The configuration changed before saved-runtime continuation. Reload and inspect the VM before starting it.");

    this->m_Configuration = coldConfiguration ? std::move(*coldConfiguration) :
        NanaBox::DeserializeConfiguration(ConfigurationFileContent);
    if (!hostedMutation) hostedMutation.emplace(this->m_Configuration, this->m_ConfigurationFilePath);


    if(m_Configuration.WcowUtilityVm.Configured)
    {
        if(Reason!=RuntimeStartReason::Normal||m_VirtualMachineRunning||m_VirtualMachine||m_OwnsVmResources)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        // This producer accepts only its small generated boot recipe. None of
        // the ordinary VM's disks, expert JSON, GPU or network effects run.
        auto recipe=nlohmann::json::parse(ConfigurationFileContent).at("NanaBox");
        for(auto const& item:recipe.items())
            if(item.key()!="Type"&&item.key()!="Version"&&item.key()!="GuestType"&&item.key()!="Name"&&
                item.key()!="HcsIdentity"&&item.key()!="ProcessorCount"&&item.key()!="MemorySize"&&item.key()!="WcowUtilityVm")
                throw winrt::hresult_invalid_argument(L"The utility-VM recipe cannot contain ordinary VM devices or expert settings.");
        if(m_Configuration.GuestType!=GuestType::Windows||!m_Configuration.HcsIdentity.HasKernelId())
            throw winrt::hresult_invalid_argument();
        auto binding=WcowCreator::ProtectedBinding(m_ConfigurationFilePath,m_Configuration.WcowUtilityVm,m_Configuration.HcsIdentity.NamespaceId,ConfigurationFileContent);
        auto managed=binding.at("ManagedId").get<std::string>();auto sid=binding.at("OwnerSid").get<std::string>();
        // Bind admission to the protected registration before native identity
        // allocation or boot/scratch asset creation. Keep it through Publish.
        WcowParentPublication::CreationAdmission creationAdmission(managed);
        auto fresh=HcsNamespaceIdentity::NewKernelId();m_Configuration.HcsIdentity.KernelId=fresh;
        if(m_Configuration.HcsIdentity.Scoped())HcsNamespaceApi::Instance().RequireScopedSupport();
        {
            HcsLayers::Store store;
            m_WcowAssets=std::make_unique<WcowCreator::Assets>(store,m_Configuration.WcowUtilityVm,fresh,managed,sid);
        }
        auto exact=WcowCreator::Document("NanaBox.Wcow."+managed+"."+fresh,m_WcowAssets->BootPath(),
            m_WcowAssets->ScratchPath(),m_Configuration.MemorySize,m_Configuration.ProcessorCount);
        m_WcowAssets->Verify();
        WcowParentPublication::CreatorContract contract;
        contract.Selected=WcowParentPublication::CreatorContract::Role::WindowsInboxUtilityVm;contract.Confidential=false;
        WcowParentPublication::NativeEpoch epoch(contract,exact,managed,sid,m_Configuration.HcsIdentity.NamespaceId,fresh,binding);
        m_VirtualMachine=epoch.OwnedSystem();
        auto generation=++m_VirtualMachineGeneration;
        m_VirtualMachine->SystemExited.add([Exited=std::move(Exited),generation](winrt::hstring const&){if(Exited)Exited(generation);});
        // Retain the exact native owner even on an uncertain Start/Publish.
        // Never retry in this runtime generation or release owned asset pins.
        auto basic=nlohmann::json::parse(winrt::to_string(m_VirtualMachine->GetProperties()));
        m_VirtualMachineGuid=CanonicalNativeCheckpointId(basic.at("RuntimeId").get<std::string>());
        m_OwnsVmResources=true;m_VirtualMachineRunning=true;m_PowerTransitionPending=true;
        m_Presence.Publish(m_ConfigurationFilePath,m_Configuration.Name,m_VirtualMachineGuid,"Starting");
        epoch.Start();auto publication=epoch.Publish(generation);
        m_VirtualMachineGuid=publication.at("Parent").at("Instance").at("RuntimeId").get<std::string>();
        m_ActiveHcsSchemaMinor=1;m_VirtualMachinePaused=false;m_PowerTransitionPending=false;
        m_Presence.Publish(m_ConfigurationFilePath,m_Configuration.Name,m_VirtualMachineGuid,"Running");
        Report("Ready");return;
    }

    // Admission precedes automatic checkpoints, ACL preparation, PCI/PMem,
    // network changes and native create/start; keep identity/link pins alive.
    HcsLayers::VmStorageScope vmStorage;
    vmStorage.Document(nlohmann::json::parse(SerializeConfiguration(this->m_Configuration)),CheckpointArtifactWorkingDirectory());

    if(Reason==RuntimeStartReason::CheckpointContinuation)
    {
        if(m_Configuration.SaveStateFile.empty())
            throw winrt::hresult_error(E_PENDING,L"The original saved execution file is missing. Cold boot is refused.");
        auto statePath=::GetAbsolutePath(winrt::to_hstring(m_Configuration.SaveStateFile).c_str());
        auto attributes=::GetFileAttributesW(statePath.c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_DIRECTORY))
            throw winrt::hresult_error(E_PENDING,L"The original saved execution file is unavailable. Cold boot is refused.");
    }

    // Read-only native catalogue/schema admission precedes host resource changes.
    NanaBox::RejectVirtualPciExpertSettings(this->m_Configuration.AdditionalHcsSettings);
    Report("Checking Virtual PCI admission");
    std::optional<NanaBox::VirtualPciPreparedDevices> PreparedPci;
    this->m_VirtualPciAdmissionLedger = {{"Operation", "NativeReadOnlyAdmission"}, {"Disposition", "Pending"}, {"HostDeviceMutated", false}};
    // Resolve only explicitly selected GPU-PV interfaces. Implicit GPU
    // placement, partition eligibility and guest support are not inferred.
    auto observeMixedGpuSelection=[&]()
    {
        auto const& gpu=m_Configuration.Gpu;
        auto const& physical=m_Configuration.VirtualPci;
        if(gpu.AssignmentMode!=GpuAssignmentMode::List||gpu.SelectedDevices.empty()||physical.Devices.empty())
            return GpuPciSelection::Observation{};
        std::vector<std::string> catalog;
        for(auto const& host:EnumeratePartitionableGpus())catalog.push_back(winrt::to_string(host.DeviceInterface));
        return GpuPciSelection::Observe(gpu.SelectedDevices,physical,catalog,[](std::string const& path)
        {return CaptureVirtualPciIdentity(path).PnpInstanceId;});
    };
    GpuPciSelection::Observation mixedGpuSelection;
    try
    {
        PreparedPci.emplace(this->m_Configuration.VirtualPci,
            (std::max)(this->m_Configuration.HcsSchemaMinor, NanaBox::RequiredHcsOptionsSchemaMinor(this->m_Configuration)));
        this->m_VirtualPciAdmissionLedger = PreparedPci->Ledger();
        mixedGpuSelection=observeMixedGpuSelection();
        if(!mixedGpuSelection.empty())
            this->m_VirtualPciAdmissionLedger["MixedGpuSelection"]="NoExactPnPOverlapObserved";
    }
    catch (winrt::hresult_error const& error)
    {
        this->m_VirtualPciAdmissionLedger["Disposition"] = "Rejected";
        this->m_VirtualPciAdmissionLedger["Error"] = winrt::to_string(error.message()); throw;
    }
    catch (std::exception const& error)
    {
        this->m_VirtualPciAdmissionLedger["Disposition"] = "Rejected";
        this->m_VirtualPciAdmissionLedger["Error"] = error.what(); throw;
    }

    // Read-only memory-image admission precedes checkpoint, ACL and network changes.
    Report("Checking persistent memory backing");
    auto PMemWorkingDirectory = NanaBox::CheckpointArtifactWorkingDirectory();
    std::vector<std::pair<std::string, bool>> PMemExistingBacking;
    for (auto const& device : this->m_Configuration.ScsiDevices)
        if (device.Type != NanaBox::ScsiDeviceType::PhysicalDevice && !device.Path.empty())
            PMemExistingBacking.emplace_back(device.Path, device.Type == NanaBox::ScsiDeviceType::VirtualImage);
    NanaBox::VirtualPMemPreparedFiles PreparedPMem(this->m_Configuration.VirtualPMem, PMemExistingBacking, PMemWorkingDirectory);

    auto kernelId=this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name);
    winrt::hstring HcsVmId = winrt::to_hstring(kernelId);
    if(this->m_Configuration.HcsIdentity.Scoped())HcsNamespaceApi::Instance().RequireScopedSupport();
    if (this->m_Configuration.Name.empty()) throw winrt::hresult_invalid_argument(L"Virtual machine name is required.");
    Report("Acquiring VM ownership");
    if (!this->m_VmMutex)
    {
        auto MutexName = NanaBox::RuntimeVmMutexName(kernelId);
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, MutexName.c_str()));
        winrt::check_pointer(Mutex.get());
        DWORD Wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (Wait == WAIT_TIMEOUT) throw winrt::hresult_error(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_last_error();
        this->m_VmMutex = std::move(Mutex);
        this->m_LockedVmName = kernelId;
        this->m_LockedHcsIdentity = this->m_Configuration.HcsIdentity;
    }
    else if (::_stricmp(this->m_LockedVmName.c_str(), kernelId.c_str()) != 0 ||
        !SameHcsNamespaceIdentity(this->m_LockedHcsIdentity,this->m_Configuration.HcsIdentity))
        throw winrt::hresult_invalid_argument(L"The virtual machine name changed while it was running.");

    // This is the same named mutex, recursively acquired on this owner
    // thread. Drop only the early recursion level after retaining m_VmMutex.
    coldOwnership.reset();

    // Cross-epoch evidence must fence this identity before any automatic
    // checkpoint, storage preparation or native create/start can mutate it.
    HcsMigration::RequireSourceStartAdmission(this->m_Configuration.HcsIdentity.NamespaceId,kernelId);

    auto pendingCheckpoint=NanaBox::NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");
    bool retainedContinuation=Reason==RuntimeStartReason::CheckpointContinuation&&
        m_PendingProductionState&&m_PendingProductionState->Recovery&&
        m_PendingProductionState->Recovery->SourceReleased&&!m_PendingProductionState->Recovery->Continued&&
        !pendingCheckpoint.is_null()&&pendingCheckpoint.at("Id")==m_PendingProductionState->Recovery->Journal->Id()&&
        pendingCheckpoint.at("Phase")=="ContinuationAwaitingThaw"&&
        pendingCheckpoint.at("Payload").at("AuthorizedContinuationContent")==ConfigurationFileContent&&
        m_PendingProductionState->Recovery->ContinuationContent==ConfigurationFileContent;
    if (!pendingCheckpoint.is_null()&&!retainedContinuation)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
            L"Recover the pending native checkpoint transaction before starting the virtual machine.");

    {
        NanaBox::HcsSystem Existing;
        // HCS reserves requestedAccess for GENERIC_ALL, including existence checks.
        HRESULT Status = OpenScopedHcsSystem(this->m_Configuration.HcsIdentity,this->m_Configuration.Name,Existing.put());
        if (SUCCEEDED(Status)) winrt::throw_hresult(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Status != HCS_E_SYSTEM_NOT_FOUND) winrt::check_hresult(Status);
    }
    if(Reason==RuntimeStartReason::Normal&&this->m_Configuration.HasCheckpointSettings&&
        this->m_Configuration.CheckpointSettings.Enabled&&this->m_Configuration.CheckpointSettings.Automatic)
    {
        Report("Creating automatic disk checkpoint before startup");
        SYSTEMTIME now{};::GetSystemTime(&now);char name[96]{};
        sprintf_s(name,"Automatic %04u-%02u-%02u %02u:%02u:%02u UTC",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
        NativeCheckpointCoordinator coordinator(this->m_ConfigurationFilePath);auto catalog=coordinator.List();
        auto captured=coordinator.CaptureStopped(name,this->m_Configuration.CheckpointSettings,NativeCheckpointConsistency::Offline,
            catalog.at("Revision").get<std::uint64_t>(),ConfigurationFileContent);
        ConfigurationFileContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        if(captured.Configuration.HcsIdentity.KernelName(captured.Configuration.Name)!=this->m_LockedVmName||
            !SameHcsNamespaceIdentity(captured.Configuration.HcsIdentity,this->m_LockedHcsIdentity)||
            ConfigurationFileContent!=std::string("\xEF\xBB\xBF")+SerializeConfiguration(captured.Configuration))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The automatic checkpoint configuration changed before startup.");
        this->m_Configuration=std::move(captured.Configuration);
    }
    NanaBox::NormalizeNetworkAdapterIds(this->m_Configuration.NetworkAdapters);
    Report("Inspecting checkpoint storage references");
    if (this->m_Configuration.GuestStateFile.empty()) this->m_Configuration.GuestStateFile = kernelId + ".vmgs";
    if (this->m_Configuration.RuntimeStateFile.empty()) this->m_Configuration.RuntimeStateFile = kernelId + ".vmrs";
    CheckpointArtifactRegistry artifactRegistry;auto artifactWorkingDirectory=CheckpointArtifactWorkingDirectory();
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,this->m_Configuration,artifactWorkingDirectory);
        if(!this->m_CheckpointArtifactRuntimeLease.empty())
        {artifactRegistry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();}
        artifactRegistry.EnrollConfiguration(this->m_ConfigurationFilePath,artifactWorkingDirectory);
        RegisterCheckpointConfigurationImports(artifactRegistry,this->m_ConfigurationFilePath,this->m_Configuration,artifactWorkingDirectory);
        RegisterCheckpointConfigurationExposures(artifactRegistry,this->m_Configuration,artifactWorkingDirectory);
        this->m_CheckpointArtifactRuntimeLease=artifactRegistry.AcquireReferences(this->m_ConfigurationFilePath,
            ExistingCheckpointConfigurationReferences(this->m_Configuration,artifactWorkingDirectory),"Runtime",kernelId,{},this->m_Configuration.HcsIdentity.NamespaceId);
    }
    bool artifactLeaseTransferred=false;
    auto artifactLeaseRollback=Mile::ScopeExitTaskHandler([&]()
    {
        if(!artifactLeaseTransferred&&!this->m_CheckpointArtifactRuntimeLease.empty())try
        {artifactRegistry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();}catch(...){}
    });

    auto grantVmAccess=[&](std::wstring const& path)
    {winrt::check_hresult(::HcsGrantVmAccess(HcsVmId.c_str(),path.c_str()));};
    Report("Validating native storage devices");
    for (NanaBox::ScsiDeviceConfiguration& ScsiDevice
        : this->m_Configuration.ScsiDevices)
    {
        if(coldInputs)coldInputs->GrantScsi(ScsiDevice,grantVmAccess);
        else NanaBox::ValidateScsiDeviceConfiguration(HcsVmId, ScsiDevice);
    }
    Report("Granting persistent memory access");
    PreparedPMem.Grant(grantVmAccess);

    Report("Preparing guest and runtime state files");
    {
        std::wstring GuestStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.GuestStateFile));
        CheckpointArtifactStore::Guard publication;
        CheckpointMaintenance::RequireFileAllowed(GuestStateFile);
        if(coldInputs)coldInputs->GrantState(DelegatedColdStart::ReferenceRole::Vmgs,GuestStateFile,grantVmAccess);
        else
        {
            if (!::PathFileExistsW(GuestStateFile.c_str()))
            {
                winrt::check_hresult(::HcsCreateEmptyGuestStateFile(GuestStateFile.c_str()));
            }
            grantVmAccess(GuestStateFile);
        }
        artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,{{GuestStateFile,CheckpointArtifactKind::GuestState}});
    }

    {
        std::wstring RuntimeStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.RuntimeStateFile));
        CheckpointArtifactStore::Guard publication;
        CheckpointMaintenance::RequireFileAllowed(RuntimeStateFile);
        if(coldInputs)coldInputs->GrantState(DelegatedColdStart::ReferenceRole::Vmrs,RuntimeStateFile,grantVmAccess);
        else
        {
            if (!::PathFileExistsW(RuntimeStateFile.c_str()))
            {
                winrt::check_hresult(::HcsCreateEmptyRuntimeStateFile(RuntimeStateFile.c_str()));
            }
            grantVmAccess(RuntimeStateFile);
        }
        artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,{{RuntimeStateFile,CheckpointArtifactKind::RuntimeState}});
    }

    if (!this->m_Configuration.SaveStateFile.empty())
    {
        std::wstring SaveStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.SaveStateFile));
        if (::PathFileExistsW(SaveStateFile.c_str()))
        {
            winrt::check_hresult(::HcsGrantVmAccess(
                HcsVmId.c_str(),
                SaveStateFile.c_str()));
        }
    }

    Report("Validating network endpoints");
    // Resolve all explicitly selected networks before changing any endpoint.
    // Never silently replace a removed switch with a different network.
    auto AvailableNetworks = NanaBox::EnumerateHostNetworks();
    std::wstring MissingNetworks;
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
    {
        if (!Adapter.Connected || Adapter.NetworkId.empty()) continue;
        auto SelectedNetwork = winrt::guid(Adapter.NetworkId);
        if (std::none_of(AvailableNetworks.begin(), AvailableNetworks.end(),
            [&](auto const& Network) { return Network.Id == SelectedNetwork; }))
        {
            if (!MissingNetworks.empty()) MissingNetworks += L"\n";
            MissingNetworks += winrt::to_hstring(Adapter.Name.empty() ? Adapter.EndpointId : Adapter.Name);
            MissingNetworks += L" (" + winrt::to_hstring(Adapter.NetworkId) + L")";
        }
    }
    if (!MissingNetworks.empty())
    {
        throw winrt::hresult_error(HCN_E_NETWORK_NOT_FOUND,
            (PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ?
                L"\u6240\u9009\u865a\u62df\u7f51\u7edc\u5df2\u4e0d\u5b58\u5728\uff0c\u8bf7\u5728\u7f51\u7edc\u8bbe\u7f6e\u4e2d\u91cd\u65b0\u9009\u62e9\u4ea4\u6362\u673a\uff1a\n" :
                L"Selected virtual networks no longer exist. Select their switches again in network settings:\n") + MissingNetworks);
    }
    // Validate every existing endpoint before modifying any host resource.
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        (void)NanaBox::HcnOpenOwnedEndpoint(winrt::guid(Adapter.EndpointId), this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name));

    Report("Preparing network endpoints");
    std::vector<NanaBox::NetworkAdapterConfiguration> CreatedEndpoints;
    bool Initialized = false;
    auto Rollback = Mile::ScopeExitTaskHandler([&]()
    {
        if (Initialized) return;
        ++this->m_VirtualMachineGeneration;
        bool Stopped = !this->m_VirtualMachine;
        if (this->m_VirtualMachine)
        {
            try { this->m_VirtualMachine->Terminate(); Stopped = true; } catch (...) {}
        }
        this->m_Plan9MountManager.reset();
        if (Stopped && this->m_MirroredNetworking) this->m_MirroredNetworking->VmExited();
        this->m_MirroredNetworking.reset();
        this->m_VirtualMachine = nullptr;
        this->m_VirtualMachineRunning = false;
        if (!Stopped) return;
        this->m_NetworkDeviceIds.clear();
        for (auto const& Adapter : CreatedEndpoints)
        {
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); } catch (...) {}
        }
    });
    for (auto& Adapter : this->m_Configuration.NetworkAdapters)
    {
        try
        {
            NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
            if (Adapter.Connected || Adapter.RetainDisconnectedDevice)
            {
                NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter,
                    Adapter.RetainDisconnectedDevice || !this->m_Configuration.SaveStateFile.empty());
                CreatedEndpoints.push_back(Adapter);
            }
        }
        catch (winrt::hresult_error const& error)
        {
            auto label = Adapter.Name.empty() ? Adapter.EndpointId : Adapter.Name;
            auto target = !Adapter.Connected && Adapter.RetainDisconnectedDevice ? std::string("private isolation") : Adapter.NetworkId;
            throw winrt::hresult_error(error.code(), L"Prepare network adapter " + winrt::to_hstring(label) +
                L" (HCN network " + winrt::to_hstring(target) + L"): " + error.message());
        }
    }

    Report("Building compute configuration");
    // Assign missing ports on a cold boot. Persist only after HCS starts,
    // along with the rest of the effective device configuration. A saved
    // execution state must keep its original virtual hardware.
    // The narrow delegated route does not authorize host serial paths.
    // Preserve the no-port recipe across starts; ordinary Start still assigns
    // and publishes its existing automatically generated console endpoints.
    if (!coldInputs && this->m_Configuration.SaveStateFile.empty() && Reason == RuntimeStartReason::Normal)
    {
        auto assign = [](std::string& pipe, char const* suffix)
        {
            if (!pipe.empty()) return;
            GUID id{};
            winrt::check_hresult(::CoCreateGuid(&id));
            pipe = std::string(R"(\\.\pipe\HCSBox-)") + winrt::to_string(winrt::to_hstring(winrt::guid(id))) + suffix;
        };
        assign(this->m_Configuration.ComPorts.ComPort1, "-COM1");
        assign(this->m_Configuration.ComPorts.ComPort2, "-COM2");
    }
    auto HcsCreationConfiguration = this->m_Configuration;
    HcsCreationConfiguration.VirtualPMem = PreparedPMem.CreationConfiguration(this->m_Configuration.VirtualPMem);
    auto HcsConfiguration = NanaBox::MakeHcsConfiguration(HcsCreationConfiguration);
    auto HcsDocument = nlohmann::json::parse(HcsConfiguration);
    this->m_ActiveHcsSchemaMinor = HcsDocument.at("SchemaVersion").at("Minor").get<std::uint32_t>();
    this->m_NetworkAdmissionSchemaMinor=0;
    try
    {
        auto basic=NanaBox::HcsGetServiceProperties(L"{\"PropertyTypes\":[\"Basic\"]}");
        this->m_NetworkAdmissionSchemaMinor=NanaBox::NetworkAdmissionSchemaMinor(this->m_ActiveHcsSchemaMinor,
            nlohmann::json::parse(winrt::to_string(basic)));
    }
    catch(...){} // Optional capability discovery cannot grant live admission.
    auto const& Devices = HcsDocument.at("VirtualMachine").at("Devices");
    if (Devices.contains("Plan9"))
    {
        for (auto const& Share : Devices.at("Plan9").at("Shares"))
        {
            auto Path = winrt::to_hstring(Share.at("Path").get<std::string>());
            auto Attributes = ::GetFileAttributesW(Path.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES || !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
                throw winrt::hresult_invalid_argument(L"Each Plan 9 share must refer to an existing host directory.");
            artifactRegistry.RegisterDirectoryExposure(Path.c_str());
        }
    }
    for (auto const& Share : this->m_Configuration.VirtualSmbShares)
        NanaBox::ValidateVirtualSmbHostDirectory(Share);
    if(Devices.contains("VirtualSmb"))for(auto const& share:Devices.at("VirtualSmb").at("Shares"))
        artifactRegistry.RegisterDirectoryExposure(winrt::to_hstring(share.at("Path").get<std::string>()).c_str());
    Report("Revalidating native device admission");
    artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,ExistingCheckpointConfigurationReferences(this->m_Configuration,artifactWorkingDirectory));
    PreparedPMem.Verify();
    try
    {
        PreparedPci->Verify(this->m_Configuration.VirtualPci);
        if(observeMixedGpuSelection()!=mixedGpuSelection)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Explicit GPU-PV host selection changed before VM creation.");
    }
    catch (winrt::hresult_error const& error)
    {
        this->m_VirtualPciAdmissionLedger["Disposition"] = "RejectedBeforeCreate";
        this->m_VirtualPciAdmissionLedger["Error"] = winrt::to_string(error.message()); throw;
    }
    catch (std::exception const& error)
    {
        this->m_VirtualPciAdmissionLedger["Disposition"] = "RejectedBeforeCreate";
        this->m_VirtualPciAdmissionLedger["Error"] = error.what(); throw;
    }
    if(coldInputs)coldInputs->VerifyNativeDocument(HcsDocument);
    Report("Creating compute system");
    this->m_VirtualMachine = winrt::make_self<NanaBox::ComputeSystem>(
        HcsVmId, winrt::to_hstring(HcsConfiguration),this->m_Configuration.HcsIdentity.NamespaceId);

    this->m_WerReport=std::make_shared<HcsWerReports::OwnerReport>(kernelId);
    this->m_VirtualMachine->SystemCrashInitiated.add([report=this->m_WerReport]()
    {report->ObserveInitiated();});
    this->m_VirtualMachine->SystemCrashReport.add([report=this->m_WerReport](winrt::hstring const& data)
    {report->Observe(data);});

    UINT_PTR Generation = ++this->m_VirtualMachineGeneration;
    this->m_VirtualMachine->SystemExited.add([Exited = std::move(Exited), Generation](winrt::hstring const&)
    {
        if (Exited) Exited(Generation);
    });

    Report("Applying network port policies");
    // Configure switch ports before guest CPUs can send any network traffic.
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        if (Adapter.Connected) NanaBox::ComputeNetworkApplyPortSettings(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);

    Report("Starting compute system");
    this->m_VirtualMachine->Start();
    this->m_UnverifiedNetworkAdapters.clear();

    Report("Configuring GPU");
    NanaBox::ComputeSystemUpdateGpu(
        this->m_VirtualMachine,
        this->m_Configuration.Gpu);

    this->m_VirtualMachineRunning = true;
    this->m_NetworkDeviceIds.clear();
    for (auto const& adapter : this->m_Configuration.NetworkAdapters)
        if (adapter.Connected || adapter.RetainDisconnectedDevice) this->m_NetworkDeviceIds.insert(adapter.EndpointId);

    Report("Reading native runtime identity");
    nlohmann::json Properties = nlohmann::json::parse(
        winrt::to_string(this->m_VirtualMachine->GetProperties()));
    this->m_VirtualMachineGuid = Properties["RuntimeId"];
    this->m_WerReport->BindRuntime(this->m_VirtualMachineGuid);
    artifactRegistry.ActivateRuntimeReferences(this->m_CheckpointArtifactRuntimeLease,this->m_VirtualMachineGuid);
    Report("Preparing guest services");
    this->m_GpuBridgeShares.clear();
    if (this->m_Configuration.GuestType == NanaBox::GuestType::Linux &&
        HcsDocument.at("VirtualMachine").at("Devices").contains("Plan9"))
        for (auto const& share : HcsDocument.at("VirtualMachine").at("Devices").at("Plan9").at("Shares"))
            if (share.at("AccessName") == "NanaBox.HostLxssLib" || share.at("AccessName") == "NanaBox.HostWslBridge")
            {
                NanaBox::Plan9ShareConfiguration bridge;
                bridge.Name = share.at("AccessName").get<std::string>(); bridge.ReadOnly = true; bridge.AllowOptions = true;
                if (share.contains("AllowedFiles")) bridge.AllowedFiles = share.at("AllowedFiles").get<std::vector<std::string>>();
                bridge.Path = share.at("Path").get<std::string>(); bridge.Port = share.at("Port").get<std::uint32_t>();
                this->m_GpuBridgeShares.push_back(std::move(bridge));
            }
    this->m_Plan9Builtins = nlohmann::json::array();
    for (auto const& Entry : NanaBox::MakePlan9GuestManifest(this->m_Configuration, HcsDocument))
    {
        if (std::none_of(this->m_Configuration.Plan9Shares.begin(), this->m_Configuration.Plan9Shares.end(),
            [&](auto const& Share) { return Entry.at("Name") == Share.Name; }))
            this->m_Plan9Builtins.push_back(Entry);
    }
    this->m_VirtualSmbManifest = nlohmann::json::array();
    auto const& HcsDevices = HcsDocument.at("VirtualMachine").at("Devices");
    if (HcsDevices.contains("VirtualSmb"))
    {
        for (auto const& Share : HcsDevices.at("VirtualSmb").at("Shares"))
        {
            auto Name = Share.at("Name").get<std::string>();
            auto Options = Share.value("Options", nlohmann::json::object());
            bool AutoMount = true;
            for (auto const& Configured : this->m_Configuration.VirtualSmbShares)
                if (Configured.Name == Name) AutoMount = Configured.AutoMount;
            this->m_VirtualSmbManifest.push_back({{"Name", Name}, {"AutoMount", AutoMount},
                {"ReadOnly", Options.value("ReadOnly", false)}, {"NoDirectmap", Options.value("NoDirectmap", false)}});
        }
    }
    this->PublishPlan9Inventory();
    if (this->m_Configuration.MirroredNetworking)
    {
        this->m_MirroredNetworking = std::make_unique<NanaBox::MirroredNetworking>(
            this->m_Configuration, winrt::guid(this->m_VirtualMachineGuid));
    }

    std::wstring RestoredPath;
    if (!this->m_Configuration.SaveStateFile.empty())
    {
        RestoredPath = ::GetAbsolutePath(winrt::to_hstring(this->m_Configuration.SaveStateFile).c_str());
        this->m_Configuration.SaveStateFile.clear();
    }
    Report("Publishing runtime configuration");
    auto UpdatedContent = NanaBox::SerializeConfiguration(this->m_Configuration);
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,this->m_Configuration,artifactWorkingDirectory);
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, UpdatedContent, &ConfigurationFileContent);
    }
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + UpdatedContent;
    this->m_OwnsVmResources = true;
    this->m_VirtualMachinePaused = false;
    this->m_PowerTransitionPending = false;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Running");
    Report("Ready");
    Initialized = true;
    artifactLeaseTransferred=true;
    if (m_Configuration.DynamicMemory.Enabled)
    {
        try
        {
            m_DynamicMemory = std::make_shared<HcsDynamicMemory>(m_Configuration, winrt::guid(m_VirtualMachineGuid));
        }
        catch (...)
        {
            ::OutputDebugStringW(L"The HCS dynamic memory worker could not be started.\n");
        }
    }
    if (m_Configuration.AutoMemoryReclaim == AutoMemoryReclaimMode::DropCache &&
        m_Configuration.GuestType == GuestType::Linux && !m_Configuration.WcowUtilityVm.Configured)
    {
        try { m_CacheReclaim = std::make_shared<GuestCacheReclaimController>(winrt::guid(m_VirtualMachineGuid)); }
        catch (...) { ::OutputDebugStringW(L"The guest cache reclaim worker could not be started.\n"); }
    }
    // An acknowledged checkpoint object follows the protected retirement and
    // reclamation transaction. Starting a saved guest is not deletion authority.
    if (!RestoredPath.empty())try
    {if(!IsAcknowledgedCheckpointArtifact(RestoredPath))::MileDeleteFileIgnoreReadonlyAttribute(RestoredPath.c_str());}
    catch(...){::OutputDebugStringW(L"Saved-state cleanup remains pending verified artifact ownership.\n");}
}

void NanaBox::VirtualMachineRuntime::PublishPlan9Inventory()
{
    bool Windows = this->m_Configuration.GuestType == NanaBox::GuestType::Windows;
    if (this->m_Configuration.GuestType != NanaBox::GuestType::Linux && !Windows) return;
    auto Manifest = this->m_Plan9Builtins;
    for (auto const& Share : this->m_Configuration.Plan9Shares)
        Manifest.push_back({{"Name", Share.Name}, {"Port", Share.Port},
            {"ReadOnly", Share.ReadOnly}, {"AutoMount", Share.AutoMount}});
    if (Windows)
    {
        auto const& Gpu = this->m_Configuration.Gpu;
        std::vector<std::string> Selected;
        if (Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::List)
            for (auto const& Device : Gpu.SelectedDevices) Selected.push_back(Device.first);
        Manifest = {{"Shares", Manifest}, {"VirtualSmbShares", this->m_VirtualSmbManifest},
            {"GpuEnabled", Gpu.EnableHostDriverStore}, {"GpuDevices", Selected}, {"HcsId", this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)}, {"HcsNamespaceId",this->m_Configuration.HcsIdentity.NamespaceId},
            {"AllGpuDevices", Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::Mirror ||
                Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::Default}};
    }
    if (this->m_Plan9MountManager)
        this->m_Plan9MountManager->Update(Manifest.dump());
    else
        this->m_Plan9MountManager = std::make_unique<NanaBox::Plan9MountManager>(
            winrt::guid(this->m_VirtualMachineGuid), Manifest.dump());
}

void NanaBox::VirtualMachineRuntime::ReleaseExitedResources()
{
    m_GuestToolMedia.reset();
    m_GuestToolStage.reset();
    m_CacheReclaim.reset();
    m_DynamicMemory.reset();
    m_WcowAssets.reset(); // Only called after the exact native epoch exit was observed.
    this->m_NetworkDeviceIds.clear();
    this->m_Presence.Reset();
    this->m_ProcessManager.reset();
    this->m_CloneManager.reset();
    this->m_HcsTemplateTransition=false;
    this->m_GuestCrashManager.reset();
    this->m_MigrationManager.reset();
    this->m_HcsMigrationTransition=false;
    this->m_Plan9MountManager.reset();
    if (this->m_MirroredNetworking) this->m_MirroredNetworking->VmExited();
    this->m_MirroredNetworking.reset();
    this->m_VirtualMachine = nullptr;
    if(!this->m_CheckpointArtifactRuntimeLease.empty())try
    {
        CheckpointArtifactRegistry registry;registry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();
        auto catalog=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List();
        auto operation=catalog.value("LastOperationId",std::string());
        if(!operation.empty())registry.ReconcilePublishedRetirement(this->m_ConfigurationFilePath,operation,CheckpointArtifactWorkingDirectory());
    }
    catch(...){::OutputDebugStringW(L"Checkpoint artifact references remain retained pending verified stopped-owner maintenance.\n");}
    if (this->m_OwnsVmResources)
    {
        for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        {
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); }
            catch (...) { ::OutputDebugStringW(Mile::WinRT::ToHResultError().message().c_str()); }
        }
    }
    this->m_OwnsVmResources = false;
}
 nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteGuestProcessRequest(nlohmann::json const& value)
 {
     auto request=HcsWorkflows::ParseProcessRequest(value);
     if(!this->m_VirtualMachineRunning||this->m_VirtualMachinePaused||this->m_PowerTransitionPending||!this->m_VirtualMachine||
         this->m_VirtualMachineGuid.empty()||request.RuntimeId!=CanonicalNativeCheckpointId(this->m_VirtualMachineGuid))
         throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh a running, unpaused runtime before process work.");
     if(!this->m_ProcessManager)this->m_ProcessManager=std::make_unique<HcsWorkflows::OwnedProcessManager>(
         this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name),this->m_VirtualMachineGuid,this->m_Configuration.HcsIdentity.NamespaceId);
     return this->m_ProcessManager->Execute(request);
 }
struct NanaBox::VirtualMachineRuntime::GuestToolStage
{
    std::filesystem::path Iso;
    std::vector<winrt::handle> Parents;
    winrt::handle Directory, File;
    CheckpointArtifacts::FileStamp Stamp;
    bool Mounted = false;

    static void RequireProtected(HANDLE handle)
    {
        PSID owner = nullptr;
        PACL acl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        winrt::check_win32(::GetSecurityInfo(handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION |
            DACL_SECURITY_INFORMATION, &owner, nullptr, &acl, nullptr, &descriptor));
        std::unique_ptr<void, decltype(&::LocalFree)> release(descriptor, ::LocalFree);
        SECURITY_DESCRIPTOR_CONTROL control{};
        DWORD revision{};
        winrt::check_bool(::GetSecurityDescriptorControl(descriptor, &control, &revision));
        if (!(control & SE_DACL_PROTECTED) || !CheckpointArtifacts::Trusted(owner) || !acl || !::IsValidAcl(acl))
            throw winrt::hresult_access_denied();
        for (DWORD i = 0; i < acl->AceCount; ++i)
        {
            void* raw = nullptr;
            winrt::check_bool(::GetAce(acl, i, &raw));
            auto ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
            if (ace->Header.AceType == ACCESS_DENIED_ACE_TYPE) continue;
            if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !::IsValidSid(&ace->SidStart))
                throw winrt::hresult_access_denied();
            // HCS can add a read ACE for the VM. Never admit an untrusted writer.
            constexpr DWORD readOnly = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE | GENERIC_READ | GENERIC_EXECUTE;
            if (!CheckpointArtifacts::Trusted(&ace->SidStart) && (ace->Mask & ~readOnly))
                throw winrt::hresult_access_denied();
        }
    }

    static std::filesystem::path Resolve(std::string const& stage)
    {
        GUID id{};
        wchar_t canonical[40]{}, windows[MAX_PATH]{};
        if (stage.size() != 38 || stage.front() != '{' || stage.back() != '}' ||
            FAILED(::CLSIDFromString(winrt::to_hstring(stage).c_str(), &id)) ||
            !::StringFromGUID2(id, canonical, 40) || _wcsicmp(canonical, winrt::to_hstring(stage).c_str()))
            throw winrt::hresult_invalid_argument();
        auto length = ::GetSystemWindowsDirectoryW(windows, MAX_PATH);
        if (!length || length >= MAX_PATH) throw winrt::hresult_error(E_FAIL);
        auto dir = std::filesystem::path(windows) / L"Temp" / (std::wstring(L"NanaBox-") + canonical);
        return dir / L"GuestTools.iso";
    }

    explicit GuestToolStage(std::filesystem::path const& iso) : Iso(iso)
    {
        auto dir = Iso.parent_path();
        Parents = CheckpointArtifacts::PinAncestors(dir);
        Directory = winrt::handle(::CreateFileW(dir.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (Directory.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_ATTRIBUTE_TAG_INFO attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(Directory.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)));
        if (!(attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw winrt::hresult_access_denied();
        RequireProtected(Directory.get());
        File = winrt::handle(::CreateFileW(Iso.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (File.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        Stamp = CheckpointArtifacts::Inspect(File.get());
        RequireProtected(File.get());
    }

    ~GuestToolStage() noexcept
    {
        if (!Mounted) return;
        try
        {
            // The read pin excludes DELETE. Recheck identity on the exclusive delete
            // handle while the original directory and its ancestors remain pinned.
            File.close();
            winrt::handle target(::CreateFileW(Iso.c_str(), DELETE | FILE_READ_ATTRIBUTES | READ_CONTROL,
                0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (target.get() == INVALID_HANDLE_VALUE) return;
            auto current = CheckpointArtifacts::Inspect(target.get());
            if (current.Identity != Stamp.Identity || current.Creation != Stamp.Creation) return;
            RequireProtected(target.get());
            FILE_DISPOSITION_INFO remove{ TRUE };
            if (!::SetFileInformationByHandle(target.get(), FileDispositionInfo, &remove, sizeof(remove))) return;
            target.close();
            // Windows rejects directory disposition if any other item remains.
            ::SetFileInformationByHandle(Directory.get(), FileDispositionInfo, &remove, sizeof(remove));
        }
        catch (...) { /* Retain any file whose identity or protection cannot be verified. */ }
    }
};

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteGuestToolMediaRequest(nlohmann::json const& request)
{
    if (!request.is_object() || !request.contains("Action") || !request.at("Action").is_string())
        throw winrt::hresult_invalid_argument();
    if (request.at("Action") == "Inspect")
    {
        if (request.size()!=1 && (request.size()!=2 || !request.contains("Stage") || !request.at("Stage").is_string()))
            throw winrt::hresult_invalid_argument();
        // Resolve here computes only the canonical spelling; it does not open
        // the target or run HCS. The cache is not native per-LUN readback.
        auto requested = request.contains("Stage") ? GuestToolStage::Resolve(request.at("Stage").get<std::string>())
            : std::filesystem::path{};
        bool const ownerRecord = m_GuestToolMedia.has_value() && m_GuestToolStage && m_GuestToolStage->Mounted;
        bool const exact = ownerRecord && !requested.empty() && m_GuestToolStage->Iso == requested;
        return {{"Success", true}, {"RuntimeId", m_VirtualMachineGuid},
            {"OwnerRecord", ownerRecord}, {"ExactStageAcknowledged", exact}, {"NativeAttachmentVerified", false}};
    }
    if (request.at("Action") == "Eject" && request.size() == 1)
        EjectGuestToolMedia();
    else if (request.at("Action") == "Mount" && request.size() == 2 &&
        request.contains("Stage") && request.at("Stage").is_string())
    {
        auto iso = GuestToolStage::Resolve(request.at("Stage").get<std::string>());
        if (m_GuestToolStage && m_GuestToolStage->Iso == iso)
        {
            MountGuestToolMedia(iso);
            return {{"Success", true}};
        }
        auto stage = std::make_shared<GuestToolStage>(iso);
        MountGuestToolMedia(stage->Iso);
        stage->Mounted = true;
        m_GuestToolStage = std::move(stage);
    }
    else throw winrt::hresult_invalid_argument();
    return {{"Success", true}};
}

void NanaBox::VirtualMachineRuntime::RequireGuestToolMediaChange() const
{
    RequireNoVirtualPciTransition();
    if (!m_VirtualMachineRunning || !m_VirtualMachine || m_VirtualMachinePaused ||
        m_PowerTransitionPending || HasHcsTemplateTransition() || HasHcsMigrationTransition() ||
        HasRetainedWerReport() || !NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null())
        throw winrt::hresult_error(E_PENDING, L"Guest tools require a running, unpaused VM with no pending transitions.");
    if (m_GuestToolMedia)
        for (auto const& device : m_Configuration.ScsiDevices)
            if (SameScsiAddress(device, *m_GuestToolMedia))
                throw winrt::hresult_illegal_method_call(L"The guest tools address is now reserved by a configured device.");
}

void NanaBox::VirtualMachineRuntime::MountGuestToolMedia(std::filesystem::path const& iso)
{
    HostedSystems::ParentMutationGuard guard(m_Configuration, m_ConfigurationFilePath);
    DynamicMemoryTransition transition(*this, true);
    RequireGuestToolMediaChange();
    auto path = std::filesystem::absolute(iso);
    if (path.native().find(L'\0') != std::wstring::npos || _wcsicmp(path.extension().c_str(), L".iso") ||
        !std::filesystem::is_regular_file(path))
        throw winrt::hresult_invalid_argument(L"Select an existing guest tools ISO file.");

    ScsiDeviceConfiguration media{};
    if (m_GuestToolMedia)
        media = *m_GuestToolMedia;
    else
    {
        // Prefer high LUNs so sequential disk additions can still use low slots.
        auto topology = m_Configuration;
        NormalizeScsiTopology(topology);
        for (auto const& controller : topology.ScsiControllers)
        {
            media.ControllerId = controller.Id;
            for (unsigned slot = 64; slot > 0; --slot)
            {
                media.Location = slot - 1;
                if (std::none_of(topology.ScsiDevices.begin(), topology.ScsiDevices.end(),
                    [&](auto const& device) { return SameScsiAddress(device, media); })) break;
                media.Location = UnassignedScsiLocation;
            }
            if (media.Location != UnassignedScsiLocation) break;
        }
        if (media.Location == UnassignedScsiLocation)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), L"No free SCSI location for guest tools.");
    }
    media.Type = ScsiDeviceType::VirtualImage;
    media.Path = winrt::to_string(path.native());
    ValidateScsiDeviceConfiguration(winrt::to_hstring(m_Configuration.HcsIdentity.KernelName(m_Configuration.Name)), media);
    if (m_GuestToolMedia)
        ComputeSystemUpdateScsiDevice(m_VirtualMachine, media);
    else
        ComputeSystemAddScsiDevice(m_VirtualMachine, media);
    m_GuestToolMedia = std::move(media);
    if (m_GuestToolStage && _wcsicmp(path.c_str(), m_GuestToolStage->Iso.c_str()))
        m_GuestToolStage.reset();
}

void NanaBox::VirtualMachineRuntime::EjectGuestToolMedia()
{
    if (!m_GuestToolMedia) return;
    HostedSystems::ParentMutationGuard guard(m_Configuration, m_ConfigurationFilePath);
    DynamicMemoryTransition transition(*this, true);
    RequireGuestToolMediaChange();
    nlohmann::json request = {
        {"ResourcePath", ScsiAttachmentResourcePath(*m_GuestToolMedia)},
        {"RequestType", "Remove"}
    };
    m_VirtualMachine->Modify(winrt::to_hstring(request.dump()));
    m_GuestToolMedia.reset();
    m_GuestToolStage.reset();
}

void NanaBox::VirtualMachineRuntime::SetPaused(bool Paused)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    RequireNoVirtualPciTransition();
    if(this->m_PowerTransitionPending)throw winrt::hresult_error(E_PENDING,L"The virtual machine has an unresolved power or saved-state transition.");
    if (!Paused && this->m_VirtualMachinePaused)
    {
        auto pending=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");
        if (!pending.is_null())
        {
            auto const& payload=pending.at("Payload");
            if (payload.value("OnlineCapture",false))
                throw winrt::hresult_illegal_method_call(L"Recover the incomplete online checkpoint before resuming the guest.");
        }
    }
    if (!Paused && !this->m_UnverifiedNetworkAdapters.empty())
        throw winrt::hresult_illegal_method_call(L"Disconnect or repair the adapter with an unverified port policy before resuming the guest.");
    if (!this->m_VirtualMachine || this->m_VirtualMachinePaused == Paused) return;
    if (Paused)
    {
        if (this->m_MirroredNetworking) this->m_MirroredNetworking->PauseSynchronization();
        try { this->m_VirtualMachine->Pause(); }
        catch (...)
        {
            if (this->m_MirroredNetworking) this->m_MirroredNetworking->ResumeSynchronization();
            throw;
        }
        this->m_VirtualMachinePaused = true;
    }
    else
    {
        this->m_VirtualMachine->Resume();
        this->m_VirtualMachinePaused = false;
        if (this->m_MirroredNetworking) this->m_MirroredNetworking->ResumeSynchronization();
    }
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, Paused ? "Paused" : "Running");
}

void NanaBox::VirtualMachineRuntime::SaveAndStop(std::function<void()> BeforeSave,
    std::function<void(winrt::hstring const&)> SaveOverride,std::function<void()> AfterPublish,std::function<void()> BeforeTerminate,std::function<void()> TerminateAccepted)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if (m_GuestToolMedia)
        throw winrt::hresult_illegal_method_call(L"Eject guest tools before saving execution state.");
    RequireNoVirtualPciTransition();
    if(m_VirtualMachineRunning&&!m_Configuration.VirtualPci.Devices.empty())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Saved execution state is unavailable while physical Virtual PCI devices are assigned.");
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending) return;
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (Expected != this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before saving the virtual machine state.");
    auto Original = this->m_Configuration;
    auto Saved = Original;
    GUID Id{};
    winrt::check_hresult(::CoCreateGuid(&Id));
    Saved.SaveStateFile = "NanaBox.SaveState-" + winrt::to_string(::FromGuid(Id)) + ".vmrs";
    auto Path = ::GetAbsolutePath(winrt::to_hstring(Saved.SaveStateFile).c_str());
    auto StateMemory = SavedStateMemoryMiB();
    if(StateMemory>UINT64_MAX/(1024ull*1024))throw winrt::hresult_invalid_argument();
    RequireCheckpointAvailableSpace(Path,StateMemory*1024ull*1024);
    if (::PathFileExistsW(Path.c_str())) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    nlohmann::json Options = {{"SaveType", "ToFile"}, {"SaveStateFilePath", winrt::to_string(Path)}};
    auto SavedContent = NanaBox::SerializeConfiguration(Saved);
    auto PublishedContent = std::string("\xEF\xBB\xBF") + SavedContent;
    auto WorkingDirectory = CheckpointArtifactWorkingDirectory();
    std::optional<CheckpointArtifactStore::Guard> SavePublication(std::in_place);
    RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,Saved,WorkingDirectory);
    // The restricted VM worker needs an existing, authorized destination.
    // Grant access only to this VM, as for the guest/runtime files at startup.
    winrt::check_hresult(::HcsCreateEmptyRuntimeStateFile(Path.c_str()));
    bool SaveFileTransferred = false;
    auto RemoveUnusedSave = Mile::ScopeExitTaskHandler([&]()
    {
        if (!SaveFileTransferred) ::DeleteFileW(Path.c_str());
    });
    winrt::check_hresult(::HcsGrantVmAccess(winrt::to_hstring(Original.HcsIdentity.KernelName(Original.Name)).c_str(), Path.c_str()));
    if(!this->m_CheckpointArtifactRuntimeLease.empty())CheckpointArtifactRegistry().ExtendReferences(this->m_CheckpointArtifactRuntimeLease,{{Path,CheckpointArtifactKind::MemoryState}});
    SavePublication.reset();
    bool InitiallyPaused = this->m_VirtualMachinePaused;
    std::wstring RecoveryErrors;
    NanaBox::SaveStateOperations Operations;
    Operations.ResumeVm = [&]() { this->m_VirtualMachine->Resume(); this->m_VirtualMachinePaused = false; };
    Operations.PauseVm = [&]()
    {
        this->m_VirtualMachine->Pause();
        this->m_VirtualMachinePaused = true;
    };
    Operations.DetachNetwork = [&]() { this->m_MirroredNetworking->DetachForSave(); };
    Operations.RestoreNetwork = [&]() { this->m_MirroredNetworking->ResumeSynchronization(); };
    Operations.DisableGpu = [&]()
    {
        NanaBox::GpuConfiguration Disabled;
        NanaBox::ComputeSystemUpdateGpu(this->m_VirtualMachine, Disabled);
    };
    Operations.RestoreGpu = [&]() { NanaBox::ComputeSystemUpdateGpu(this->m_VirtualMachine, Original.Gpu); };
    Operations.Save = [&]()
    {
        // SaveStateTransaction owns cleanup once it attempts the save. It must
        // retain a published state file if configuration rollback fails.
        if(BeforeSave)BeforeSave();
        SaveFileTransferred = true;
        if(SaveOverride)SaveOverride(winrt::to_hstring(Options.dump()));
        else this->m_VirtualMachine->Save(winrt::to_hstring(Options.dump()));
    };
    Operations.Publish = [&]()
    {
        // Production saves become non-rollbackable when publication begins.
        // Fence the saved owner before any publication step can throw, including
        // failures before the persisted configuration is updated or at Terminate.
        if(SaveOverride)this->m_PowerTransitionPending = true;
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,Saved,WorkingDirectory);
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, SavedContent, &Expected);
        this->m_Configuration = Saved;
        this->m_PersistedConfigurationContent = PublishedContent;
    };
    Operations.Unpublish = [&]()
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,Original,WorkingDirectory);
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Expected.substr(3), &PublishedContent);
        this->m_Configuration = Original;
        this->m_PersistedConfigurationContent = Expected;
    };
    Operations.RemoveSave = [&]()
    {
        // Production owns a captured native target identity. Its callback must
        // clean that exact failed output before authorizing ordinary rollback.
        if(SaveOverride)return;
        if (!::DeleteFileW(Path.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND)
            winrt::throw_last_error();
    };
    Operations.Terminate = [&]()
    {
        if(BeforeTerminate)BeforeTerminate();PrepareOwnedTerminationProof();auto generation=m_VirtualMachineGeneration;
        this->m_VirtualMachine->Terminate([&,generation]()
        {ObserveOwnedTerminationAccepted(generation);if(TerminateAccepted)TerminateAccepted();});
    };
    Operations.RollbackError = [&](char const* Stage)
    {
        RecoveryErrors += L"\n" + std::wstring(winrt::to_hstring(Stage).c_str()) + L": " +
            Mile::WinRT::ToHResultError().message().c_str();
    };
    try
    {
        NanaBox::SaveStateTransaction(InitiallyPaused,
            Original.Gpu.AssignmentMode != NanaBox::GpuAssignmentMode::Disabled,
            this->m_MirroredNetworking != nullptr, Operations,static_cast<bool>(SaveOverride));
        this->m_PowerTransitionPending = true;
        if(AfterPublish)AfterPublish();
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
    }
    catch (SaveStateNativePending const&){throw;}
    catch (...)
    {
        auto Error = Mile::WinRT::ToHResultError();
        if (this->m_MirroredNetworking && this->m_VirtualMachinePaused)
        {
            try { this->m_MirroredNetworking->PauseSynchronization(); }
            catch (...) { RecoveryErrors += L"\n" + std::wstring(Mile::WinRT::ToHResultError().message().c_str()); }
        }
        throw winrt::hresult_error(Error.code(),
            winrt::hstring(std::wstring(Error.message().c_str()) + RecoveryErrors));
    }
}

void NanaBox::VirtualMachineRuntime::RequestShutdown(std::function<void()> const& VerifyAdmission)
{
    DynamicMemoryTransition MemoryTransition(*this, false);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    RequireNoVirtualPciTransition();
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine)
        throw winrt::hresult_error(E_FAIL, L"The virtual machine is not running.");
    if (this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    if (VerifyAdmission) VerifyAdmission();
    bool WasPaused = this->m_VirtualMachinePaused;
    if (WasPaused) this->SetPaused(false);
    bool GuestShutdownSubmitted = false;
    try
    {
        auto Runtime = winrt::guid(this->m_VirtualMachineGuid);
        nlohmann::json Capabilities;
        HRESULT CapabilityError = S_OK;
        winrt::hstring CapabilityMessage;
        // A successful native request need not mean that the guest has a
        // shutdown integration device. Select the explicitly enabled provider
        // before submitting any power operation when that channel is absent.
        try { Capabilities = NanaBox::QueryGuestLinuxLifecycle(Runtime, true); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            CapabilityError = Error.code(); CapabilityMessage = Error.message();
        } // Guests without this optional service keep native power.
        auto GuestAvailable = [&]()
        {
            return Capabilities.is_object() && Capabilities.value("Supported", false) &&
                Capabilities.contains("GuestToolShutdown") &&
                Capabilities.at("GuestToolShutdown").is_object() &&
                Capabilities.at("GuestToolShutdown").value("Enabled", false) &&
                Capabilities.at("GuestToolShutdown").value("Available", false);
        };
        auto SubmitGuestShutdown = [&]()
        {
            if (!GuestAvailable())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                    L"Native shutdown is unavailable. Enable normal shutdown in a compatible NanaBox guest service.");
            auto Boot = Capabilities.at("GuestToolShutdown").at("BootId").get<std::string>();
            if (CanonicalNativeCheckpointId(Boot) != Boot)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
                    L"The guest did not provide a valid boot identity for normal shutdown.");
            GUID Operation{};winrt::check_hresult(::CoCreateGuid(&Operation));
            auto Nonce = CanonicalNativeCheckpointId(winrt::to_string(::FromGuid(Operation)));
            // Lost acknowledgement cannot prove that shutdown did not start.
            if (VerifyAdmission) VerifyAdmission();
            GuestShutdownSubmitted = true;
            this->m_PowerTransitionPending = true;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
            (void)NanaBox::RequestGuestLinuxShutdown(Runtime, Boot, Nonce);
        };
        auto ExplicitlyAbsent = [&](char const* Key)
        {
            return Capabilities.contains(Key) && Capabilities.at(Key).is_boolean() &&
                !Capabilities.at(Key).get<bool>();
        };
        if (GuestAvailable() && (ExplicitlyAbsent("ShutdownIntegrationDeviceExposed") ||
            ExplicitlyAbsent("ShutdownIntegrationDriverBound")))
        {
            SubmitGuestShutdown();
        }
        else
        {
            if (VerifyAdmission) VerifyAdmission();
            try { this->m_VirtualMachine->Shutdown([this]() noexcept { m_PowerTransitionPending = true; }); }
            catch (winrt::hresult_error const& NativeError)
            {
                // Never issue a second operation after native success, timeout
                // or an uncertain failure. Only unsupported permits fallback.
                if (NativeError.code() != HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) &&
                    NativeError.code() != E_NOTIMPL) throw;
                this->m_PowerTransitionPending = false;
                if (FAILED(CapabilityError))
                    throw winrt::hresult_error(CapabilityError,
                        winrt::hstring(std::wstring(L"Native shutdown is unavailable; guest capability query failed: ") + CapabilityMessage.c_str()));
                SubmitGuestShutdown();
            }
        }
    }
    catch (...)
    {
        if (WasPaused && !GuestShutdownSubmitted && !m_PowerTransitionPending)
        { try { this->SetPaused(true); } catch (...) {} }
        throw;
    }
    this->m_PowerTransitionPending = true;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
}

void NanaBox::VirtualMachineRuntime::ForcePowerOff()
{
    DynamicMemoryTransition MemoryTransition(*this, false);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine)
        throw winrt::hresult_error(E_FAIL, L"The virtual machine is not running.");
    if(HasAcceptedTerminationForCurrentEpoch())return;
    PrepareOwnedTerminationProof();auto generation=m_VirtualMachineGeneration;
    this->m_VirtualMachine->Terminate([this,generation]() noexcept {ObserveOwnedTerminationAccepted(generation);});
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
}

bool NanaBox::VirtualMachineRuntime::AcceptExit(UINT_PTR Generation)
{
    if (Generation != this->m_VirtualMachineGeneration || !this->m_OwnsVmResources) return false;
    m_CacheReclaim.reset();
    m_DynamicMemory.reset();
    m_ExitedRuntimeGeneration=Generation;
    if(m_TerminationGeneration==Generation&&m_TerminationRuntimeId==m_VirtualMachineGuid)
    {m_TerminationAccepted=false;m_TerminationGeneration=0;m_TerminationRuntimeId.clear();}
    // Matching original-epoch exit is the retirement proof; never a pending flag.
    m_VirtualPciLive.reset(); // Unresolved native operation + lease transfer to reaper; journal remains.
    this->m_VirtualMachineRunning = false;
    this->m_VirtualMachinePaused = false;
    this->m_PowerTransitionPending = false;
    // The owner queue must stay reachable after source Stop for CommitTarget,
    // and after a crash while the bounded report grace period is active.
    if((this->m_HcsMigrationTransition&&!this->HasCommittedMigrationTarget())||this->HasRetainedWerReport())return true;
    this->ReleaseExitedResources();
    return true;
}

bool NanaBox::VirtualMachineRuntime::CompleteRetainedExit()
{
    if(this->m_VirtualMachineRunning||this->HasRetainedWerReport()||
        (this->m_HcsMigrationTransition&&!this->HasCommittedMigrationTarget()))return false;
    if(this->m_OwnsVmResources)this->ReleaseExitedResources();
    return true;
}

void NanaBox::VirtualMachineRuntime::AttachNetworkAdapter(NetworkAdapterConfiguration& Adapter)
{
    NanaBox::RequireRunningNetworkDeviceChange(this->m_VirtualMachinePaused);
    bool logicalConnection = Adapter.Connected;
    bool guarded = NanaBox::RequireSafeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor,
        logicalConnection, Adapter.PortSettings.Configured);
    Adapter.Connected = false;
    auto AttachedConfiguration = Adapter;
    AttachedConfiguration.Connected = true;
    NanaBox::ComputeSystemAddNetworkAdapter(this->m_VirtualMachine, AttachedConfiguration, guarded);
    this->m_NetworkDeviceIds.insert(Adapter.EndpointId);
    Adapter.Connected = logicalConnection;
    try
    {
        NanaBox::ComputeNetworkApplyPortSettings(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
        if (guarded) NanaBox::ComputeSystemSetNetworkAdapterConnection(this->m_VirtualMachine, AttachedConfiguration, true);
        this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
    }
    catch (...)
    {
        auto Failure = Mile::WinRT::ToHResultError();
        try
        {
            NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Adapter);
            this->m_NetworkDeviceIds.erase(Adapter.EndpointId);
            Adapter.Connected = false;
            this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
        }
        catch (...)
        {
            this->m_UnverifiedNetworkAdapters.insert(Adapter.EndpointId);
            throw winrt::hresult_error(Failure.code(), Failure.message() +
                L"\nThe guest remains paused because adapter rollback failed: " + Mile::WinRT::ToHResultError().message());
        }
        throw Failure;
    }
}

void NanaBox::VirtualMachineRuntime::SetRetainedNetworkConnected(size_t Index, bool Connected)
{
    auto original = this->m_Configuration.NetworkAdapters.at(Index);
    auto desired = original; desired.Connected = Connected;
    NanaBox::RequireRunningNetworkDeviceChange(this->m_VirtualMachinePaused);
    (void)NanaBox::RequireSafeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor,
        desired.Connected, desired.PortSettings.Configured);
    auto expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (expected != this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Reload pending configuration changes first.");
    auto owner = this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name);
    if (!Connected)
    {
        // Verify/create the empty private destination before detaching a live
        // port. No selected physical or host-connected switch is modified.
        DisconnectedNetworkStore store(desired.EndpointId, true);
        (void)store.Ensure(owner);
    }
    bool oldPresent = this->m_NetworkDeviceIds.count(original.EndpointId) != 0;
    bool removed = !oldPresent, created = false;
    try
    {
        if (oldPresent)
        {
            ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, original);
            this->m_NetworkDeviceIds.erase(original.EndpointId); removed = true;
        }
        ComputeNetworkDeleteEndpoint(owner, original);
        ComputeNetworkCreateEndpoint(owner, desired, true); created = true;
        this->AttachNetworkAdapter(desired);
        auto updated = this->m_Configuration; updated.NetworkAdapters.at(Index) = desired;
        auto content = SerializeConfiguration(updated);
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,updated,CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, content, &expected);
        this->m_Configuration = std::move(updated);
        this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + content;
    }
    catch (...)
    {
        auto failure = Mile::WinRT::ToHResultError();
        if (!removed) throw;
        if (created && !desired.Connected && this->m_NetworkDeviceIds.count(desired.EndpointId) &&
            original.Connected && original.PortSettings.Configured &&
            !NanaBox::SupportsNativeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor))
        {
            // A persistence race must not undo isolation by reconnecting an
            // unconfigured live port on an older schema. Preserve actual state.
            this->m_Configuration.NetworkAdapters.at(Index) = desired;
            throw winrt::hresult_error(failure.code(), failure.message() +
                L"\nThe adapter remains isolated; restoring its port policies requires applying settings while stopped.");
        }
        try
        {
            if (created && this->m_NetworkDeviceIds.count(desired.EndpointId))
            {
                ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, desired);
                this->m_NetworkDeviceIds.erase(desired.EndpointId);
            }
            if (created) ComputeNetworkDeleteEndpoint(owner, desired);
            if (oldPresent)
            {
                ComputeNetworkCreateEndpoint(owner, original, true);
                this->AttachNetworkAdapter(original);
            }
            this->m_Configuration.NetworkAdapters.at(Index) = original;
        }
        catch (...)
        {
            this->m_Configuration.NetworkAdapters.at(Index).Connected = false;
            this->m_UnverifiedNetworkAdapters.insert(original.EndpointId);
            throw winrt::hresult_error(failure.code(), failure.message() + L"\nRestore retained network device: " + Mile::WinRT::ToHResultError().message());
        }
        throw failure;
    }
}

void NanaBox::VirtualMachineRuntime::SetNetworkAdapterConnected(size_t Index, bool Connected)
{
    RequireNoVirtualPciTransition();
    if (!this->m_VirtualMachineRunning || this->m_PowerTransitionPending || !this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call();
    auto& Current = this->m_Configuration.NetworkAdapters.at(Index);
    if (Current.Connected == Connected) return;
    NanaBox::RequireRunningNetworkDeviceChange(this->m_VirtualMachinePaused);
    (void)NanaBox::RequireSafeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor,
        Connected, Current.PortSettings.Configured);
    if (Current.RetainDisconnectedDevice) { this->SetRetainedNetworkConnected(Index, Connected); return; }
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (Expected != this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before changing the network connection.");
    auto Desired = Current;
    Desired.Connected = Connected;
    bool CreatedEndpoint = false;
    if (Connected)
    {
        auto Endpoint = NanaBox::HcnOpenOwnedEndpoint(winrt::guid(Current.EndpointId), this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name));
        if (!Endpoint)
        {
            NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired);
            CreatedEndpoint = true;
        }
        try { this->AttachNetworkAdapter(Desired); }
        catch (...)
        {
            auto Failure = Mile::WinRT::ToHResultError();
            if (Desired.Connected) Current = Desired;
            if (CreatedEndpoint && !Desired.Connected)
                try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired); }
                catch (...) { throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nEndpoint cleanup: " + Mile::WinRT::ToHResultError().message()); }
            throw Failure;
        }
    }
    else
    {
        NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Current);
        this->m_NetworkDeviceIds.erase(Current.EndpointId);
        this->m_UnverifiedNetworkAdapters.erase(Current.EndpointId);
    }

    auto Updated = this->m_Configuration;
    Updated.NetworkAdapters[Index] = Desired;
    try
    {
        auto Content = NanaBox::SerializeConfiguration(Updated);
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,Updated,CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Content, &Expected);
        this->m_Configuration = std::move(Updated);
        this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + Content;
    }
    catch (...)
    {
        auto Failure = Mile::WinRT::ToHResultError();
        try
        {
            if (Connected)
            {
                NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Desired);
                this->m_NetworkDeviceIds.erase(Desired.EndpointId);
                this->m_UnverifiedNetworkAdapters.erase(Desired.EndpointId);
            }
            else
            {
                if (Current.PortSettings.Configured && !NanaBox::SupportsNativeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor))
                {
                    // Persistence failed after a successful disconnect. A live
                    // rollback lacks native disabled-device admission here.
                    // Keep the safe observed state and report the original error.
                    Current.Connected = false;
                    throw winrt::hresult_error(E_FAIL,
                        L"The adapter remains disconnected because restoring its port policies safely requires a stopped guest.");
                }
                auto Restored = Current;
                try { this->AttachNetworkAdapter(Restored); }
                catch (...) { Current = Restored; throw; }
            }
        }
        catch (...)
        {
            // Retain the actual runtime state when recovery fails.
            if (Connected) Current = Desired;
            throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nRestore network connection: " + Mile::WinRT::ToHResultError().message());
        }
        if (CreatedEndpoint)
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired); }
            catch (...) { throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nEndpoint cleanup: " + Mile::WinRT::ToHResultError().message()); }
        throw Failure;
    }
}

void NanaBox::VirtualMachineRuntime::ApplyDeviceConfiguration(VirtualMachineConfiguration& Configuration, std::wstring& Errors)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    auto checkpointPending=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");
    if (!checkpointPending.is_null() && checkpointPending.at("Payload").value("OnlineCapture",false))
        throw winrt::hresult_illegal_method_call(L"Recover the pending online checkpoint before changing device configuration.");
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    if (m_GuestToolMedia)
    {
        NormalizeScsiTopology(Configuration);
        for (auto const& device : Configuration.ScsiDevices)
            if (SameScsiAddress(device, *m_GuestToolMedia))
                throw winrt::hresult_illegal_method_call(L"Eject guest tools before using their SCSI location.");
    }
    auto Report = [&](std::wstring const& Setting)
    {
        auto Error = Mile::WinRT::ToHResultError();
        Errors += Setting + L": " + Error.message().c_str() + L"\n";
    };
    NanaBox::NormalizeNetworkAdapterIds(Configuration.NetworkAdapters);
    if ((m_Configuration.DynamicMemory.Enabled || Configuration.DynamicMemory.Enabled) &&
        m_Configuration.MemorySize != Configuration.MemorySize)
        throw winrt::hresult_illegal_method_call(L"Shut down the VM before changing startup memory while changing or using dynamic memory.");
    if(!NanaBox::SameRunningHcsCreationOptions(this->m_Configuration,Configuration))
        throw winrt::hresult_illegal_method_call(
            L"These HCS device, processor or memory options require a full VM shutdown and startup. The live devices were not changed.");
    // Reject unsupported network edits before memory, GPU, port, storage or
    // artifact-reference changes can produce an unpersisted partial reload.
    bool NetworkChanged = Configuration.NetworkAdapters.size() != this->m_Configuration.NetworkAdapters.size();
    for (auto const& Adapter : Configuration.NetworkAdapters)
    {
        auto Previous = std::find_if(this->m_Configuration.NetworkAdapters.begin(), this->m_Configuration.NetworkAdapters.end(),
            [&](auto const& Entry) { return Entry.EndpointId == Adapter.EndpointId; });
        bool changed = Previous == this->m_Configuration.NetworkAdapters.end() ||
            !NanaBox::SameNetworkAdapter(*Previous, Adapter) ||
            (this->m_NetworkDeviceIds.count(Adapter.EndpointId) != 0) != (Adapter.Connected || Adapter.RetainDisconnectedDevice) ||
            this->m_UnverifiedNetworkAdapters.count(Adapter.EndpointId);
        if (changed)
        {
            NetworkChanged = true;
            // Preflight every addition before removing any existing NIC.
            (void)NanaBox::RequireSafeNetworkAdmission(this->m_NetworkAdmissionSchemaMinor,
                Adapter.Connected, Adapter.PortSettings.Configured);
        }
    }
    if (NetworkChanged) NanaBox::RequireRunningNetworkDeviceChange(this->m_VirtualMachinePaused);
    if(this->m_CheckpointArtifactRuntimeLease.empty())throw winrt::hresult_illegal_method_call(L"Restart this runtime before changing tracked storage references.");
    CheckpointArtifactRegistry artifactRegistry;auto workingDirectory=CheckpointArtifactWorkingDirectory();
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,Configuration,workingDirectory);
        RegisterCheckpointConfigurationImports(artifactRegistry,this->m_ConfigurationFilePath,Configuration,workingDirectory);
        artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,ExistingCheckpointConfigurationReferences(Configuration,workingDirectory));
        RegisterCheckpointConfigurationExposures(artifactRegistry,Configuration,workingDirectory);
    }
    if (this->m_Configuration.MemorySize != Configuration.MemorySize)
    {
        try
        {
            NanaBox::ComputeSystemUpdateMemorySize(
                this->m_VirtualMachine,
                Configuration.MemorySize);
            this->m_Configuration.MemorySize =
                Configuration.MemorySize;
            // A static resize establishes a new starting assignment for a future live enable.
            m_DynamicMemory.reset();
        }
        catch (...)
        {
            Report(L"Memory");
        }
    }

    if (0 != ::_stricmp(
        this->m_Configuration.ComPorts.ComPort1.c_str(),
        Configuration.ComPorts.ComPort1.c_str()))
    {
        try
        {
            if (this->m_Configuration.ComPorts.ComPort1.empty())
            {
                NanaBox::ComputeSystemAddComPort(
                    this->m_VirtualMachine,
                    0,
                    Configuration.ComPorts.ComPort1);
            }
            else if (Configuration.ComPorts.ComPort1.empty())
            {
                NanaBox::ComputeSystemRemoveComPort(
                    this->m_VirtualMachine,
                    0,
                    this->m_Configuration.ComPorts.ComPort1);
            }
            else
            {
                NanaBox::ComputeSystemUpdateComPort(
                    this->m_VirtualMachine,
                    0,
                    Configuration.ComPorts.ComPort1);
            }

            this->m_Configuration.ComPorts.ComPort1 =
                Configuration.ComPorts.ComPort1;
        }
        catch (...)
        {
            Report(L"COM1");
        }
    }

    if (0 != ::_stricmp(
        this->m_Configuration.ComPorts.ComPort2.c_str(),
        Configuration.ComPorts.ComPort2.c_str()))
    {
        try
        {
            if (this->m_Configuration.ComPorts.ComPort2.empty())
            {
                NanaBox::ComputeSystemAddComPort(
                    this->m_VirtualMachine,
                    1,
                    Configuration.ComPorts.ComPort2);
            }
            else if (Configuration.ComPorts.ComPort2.empty())
            {
                NanaBox::ComputeSystemRemoveComPort(
                    this->m_VirtualMachine,
                    1,
                    this->m_Configuration.ComPorts.ComPort2);
            }
            else
            {
                NanaBox::ComputeSystemUpdateComPort(
                    this->m_VirtualMachine,
                    1,
                    Configuration.ComPorts.ComPort2);
            }

            this->m_Configuration.ComPorts.ComPort2 =
                Configuration.ComPorts.ComPort2;
        }
        catch (...)
        {
            Report(L"COM2");
        }
    }

    if (this->m_Configuration.Gpu.AssignmentMode != Configuration.Gpu.AssignmentMode ||
        this->m_Configuration.Gpu.SelectedDevices != Configuration.Gpu.SelectedDevices)
    try
    {
        NanaBox::ComputeSystemUpdateGpu(
            this->m_VirtualMachine,
            Configuration.Gpu);
        this->m_Configuration.Gpu.AssignmentMode = Configuration.Gpu.AssignmentMode;
        this->m_Configuration.Gpu.SelectedDevices = Configuration.Gpu.SelectedDevices;
        this->PublishPlan9Inventory();
    }
    catch (...)
    {
        Report(L"GPU assignment");
    }

    {
        auto ReportAdapter = [&](NanaBox::NetworkAdapterConfiguration const& Adapter, char const* Operation)
        {
            Report(winrt::to_hstring(std::string(Operation) + " network adapter " + Adapter.EndpointId).c_str());
        };
        this->m_Configuration.NetworkAdapters = NanaBox::ReconcileNetworkAdapters(
            this->m_Configuration.NetworkAdapters, Configuration.NetworkAdapters,
            [&](NanaBox::NetworkAdapterConfiguration& Adapter)
            {
                if (this->m_NetworkDeviceIds.count(Adapter.EndpointId))
                {
                    NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Adapter);
                    this->m_NetworkDeviceIds.erase(Adapter.EndpointId);
                    Adapter.Connected = false;
                    this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
                }
                NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
            },
            [&](NanaBox::NetworkAdapterConfiguration& Adapter, bool LogicalConnection)
            {
                NanaBox::PrepareNetworkAttachment(Adapter, LogicalConnection, [&]
                {
                    NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
                    NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter, Adapter.RetainDisconnectedDevice);
                });
                try
                {
                    this->AttachNetworkAdapter(Adapter);
                }
                catch (...)
                {
                    if (!Adapter.Connected)
                        try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); } catch (...) {}
                    throw;
                }
            },
            ReportAdapter,
            [&](NanaBox::NetworkAdapterConfiguration const& Previous, NanaBox::NetworkAdapterConfiguration const& Desired)
            {
                // A failed retained-device attachment leaves the same logical
                // disconnected configuration. Compare physical state as well
                // so a later reload can repair it instead of skipping forever.
                return !this->m_UnverifiedNetworkAdapters.count(Previous.EndpointId) &&
                    (this->m_NetworkDeviceIds.count(Previous.EndpointId) != 0) ==
                    (Desired.Connected || Desired.RetainDisconnectedDevice);
            });
    }

    {
        NanaBox::NormalizeScsiTopology(this->m_Configuration);
        NanaBox::NormalizeScsiTopology(Configuration);
        std::map<std::string, std::string> BackingIdentities;
        auto Identity = [&](auto const& Device) -> std::string const&
        {
            auto Key = std::to_string(static_cast<unsigned>(Device.Type)) + ":" + Device.Path;
            auto Found = BackingIdentities.find(Key);
            if (Found == BackingIdentities.end())
                Found = BackingIdentities.emplace(Key, NanaBox::GetScsiBackingIdentity(Device)).first;
            return Found->second;
        };
        auto SameBacking = [&](auto const& Left, auto const& Right)
        {
            return Left.Type == Right.Type && !Left.Path.empty() && !Right.Path.empty() && Identity(Left) == Identity(Right);
        };
        try
        {
            this->m_Configuration.ScsiDevices = NanaBox::ReconcileScsiDevices(
                this->m_Configuration, Configuration, SameBacking,
                [&](auto const& Device)
                {
                    NanaBox::ValidateScsiDeviceConfiguration(winrt::to_hstring(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)), Device);
                    NanaBox::ComputeSystemAddScsiDevice(this->m_VirtualMachine, Device);
                },
                [&](auto const& Device)
                {
                    NanaBox::ValidateScsiDeviceConfiguration(winrt::to_hstring(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)), Device);
                    NanaBox::ComputeSystemUpdateScsiDevice(this->m_VirtualMachine, Device);
                },
                [&](char const* Operation, auto const& Device)
                {
                    Report((std::wstring(winrt::to_hstring(Operation)) + L" SCSI device " +
                        winrt::to_hstring(Device.ControllerId).c_str() + L":" + std::to_wstring(Device.Location)).c_str());
                });
            for (auto& Controller : this->m_Configuration.ScsiControllers)
                for (auto const& Desired : Configuration.ScsiControllers)
                    if (NanaBox::ScsiControllerKey(Controller.Id) == NanaBox::ScsiControllerKey(Desired.Id)) Controller.Name = Desired.Name;
        }
        catch (...) { Report(L"SCSI configuration"); }
    }

    // Built-in GPU bridge shares cannot be overridden by custom share names.
    // Reconcile their typed source policy through the same remove/replace/restore path.
    if (Configuration.GuestType == NanaBox::GuestType::Linux && Configuration.Gpu.EnableHostDriverStore)
    {
        try
        {
            auto document = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(Configuration));
            std::vector<NanaBox::Plan9ShareConfiguration> desired;
            auto const& devices = document.at("VirtualMachine").at("Devices");
            if (devices.contains("Plan9"))
                for (auto const& share : devices.at("Plan9").at("Shares"))
                    if (share.at("AccessName") == "NanaBox.HostLxssLib" || share.at("AccessName") == "NanaBox.HostWslBridge")
                    {
                        NanaBox::Plan9ShareConfiguration bridge;
                        bridge.Name = share.at("AccessName").get<std::string>(); bridge.ReadOnly = true; bridge.AllowOptions = true;
                        if (share.contains("AllowedFiles")) bridge.AllowedFiles = share.at("AllowedFiles").get<std::vector<std::string>>();
                        bridge.Path = share.at("Path").get<std::string>(); bridge.Port = share.at("Port").get<std::uint32_t>();
                        desired.push_back(std::move(bridge));
                    }
            if (desired.empty() || desired.size() > 2)
                throw winrt::hresult_invalid_argument(L"The selected GPU bridge source is unavailable.");
            auto same = [](auto const& a, auto const& b)
            { return NanaBox::MakeHcsPlan9Share(a) == NanaBox::MakeHcsPlan9Share(b); };
            bool changed = this->m_GpuBridgeShares.size() != desired.size() ||
                !std::equal(this->m_GpuBridgeShares.begin(), this->m_GpuBridgeShares.end(), desired.begin(), desired.end(), same);
            if (changed)
            {
                if (this->m_VirtualMachinePaused)
                    throw winrt::hresult_invalid_argument(L"Live GPU bridge changes require a running Linux guest.");
                this->m_Plan9MountManager.reset();
                this->m_GpuBridgeShares = NanaBox::ReconcilePlan9Shares(
                    this->m_GpuBridgeShares, desired, NanaBox::EqualPlan9ShareName, same,
                    [&](auto const& share) { NanaBox::PrepareGuestPlan9ShareRemoval(winrt::guid(this->m_VirtualMachineGuid), share.Name, share.Port); },
                    [&](auto const& share) { NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, share, false); },
                    [&](auto const& share) { NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, share, true); },
                    [&](auto const&, char const* action) { Report(winrt::to_hstring(std::string(action) + " GPU bridge share").c_str()); });
                auto& builtins = this->m_Plan9Builtins;
                builtins.erase(std::remove_if(builtins.begin(), builtins.end(), [](auto const& entry)
                    { return entry.at("Name") == "NanaBox.HostLxssLib" || entry.at("Name") == "NanaBox.HostWslBridge"; }), builtins.end());
                for (auto const& share : this->m_GpuBridgeShares)
                    builtins.push_back({{"Name", share.Name}, {"Port", share.Port}, {"ReadOnly", true}, {"AutoMount", true}});
            }
            if (this->m_GpuBridgeShares.size() == desired.size() &&
                std::equal(this->m_GpuBridgeShares.begin(), this->m_GpuBridgeShares.end(), desired.begin(), desired.end(), same))
                this->m_Configuration.Gpu.LiveShareSource = Configuration.Gpu.LiveShareSource;
            this->PublishPlan9Inventory();
        }
        catch (...) { Report(L"GPU bridge source"); }
    }
    else
        this->m_Configuration.Gpu.LiveShareSource = Configuration.Gpu.LiveShareSource;

    {
        auto const& Current = this->m_Configuration.Plan9Shares;
        auto const& Desired = Configuration.Plan9Shares;
        auto SameProvider = [](auto const& Left, auto const& Right)
        {
            return NanaBox::MakeHcsPlan9Share(Left) == NanaBox::MakeHcsPlan9Share(Right);
        };
        bool Changed = Current.size() != Desired.size() ||
            !std::equal(Current.begin(), Current.end(), Desired.begin(), Desired.end(),
                [&](auto const& Left, auto const& Right)
                { return Left.AutoMount == Right.AutoMount && SameProvider(Left, Right); });
        if (Changed)
        {
            try
            {
                if (this->m_Configuration.GuestType != NanaBox::GuestType::Linux || this->m_VirtualMachinePaused)
                    throw winrt::hresult_invalid_argument(L"Live Plan 9 changes require a running Linux guest.");
                for (auto const& Share : Desired)
                {
                    NanaBox::ValidatePlan9HostDirectory(Share);
                    for (auto const& Builtin : this->m_Plan9Builtins)
                    {
                        NanaBox::Plan9ShareConfiguration Identity;
                        Identity.Name = Builtin.at("Name").get<std::string>();
                        if (NanaBox::EqualPlan9ShareName(Share, Identity))
                            throw winrt::hresult_invalid_argument(L"The share name is reserved for the host driver store.");
                    }
                }
                // No inventory update can remount a share during its removal.
                this->m_Plan9MountManager.reset();
                this->m_Configuration.Plan9Shares = NanaBox::ReconcilePlan9Shares(
                    Current, Desired, NanaBox::EqualPlan9ShareName, SameProvider,
                    [&](auto const& Share)
                    {
                        NanaBox::PrepareGuestPlan9ShareRemoval(winrt::guid(this->m_VirtualMachineGuid),
                            Share.Name, Share.Port);
                    },
                    [&](auto const& Share)
                    {
                        NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, Share, false);
                    },
                    [&](auto const& Share)
                    {
                        NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, Share, true);
                    },
                    [&](auto const& Share, char const* Action)
                    {
                        Report(winrt::to_hstring(std::string(Action) + " Plan9 share " + Share.Name).c_str());
                    });
            }
            catch (...)
            {
                Report(L"Plan9 shares");
            }
            try { this->PublishPlan9Inventory(); }
            catch (...) { Report(L"Publish Plan9 inventory"); }
        }
    }

    {
        auto const& Current = this->m_Configuration.VirtualSmbShares;
        auto const& Desired = Configuration.VirtualSmbShares;
        auto SameProvider = [](auto const& Left, auto const& Right)
        {
            return NanaBox::MakeHcsVirtualSmbShare(Left) == NanaBox::MakeHcsVirtualSmbShare(Right);
        };
        bool Changed = Current.size() != Desired.size() ||
            !std::equal(Current.begin(), Current.end(), Desired.begin(), Desired.end(),
                [&](auto const& Left, auto const& Right)
                { return Left.AutoMount == Right.AutoMount && SameProvider(Left, Right); });
        if (Changed)
        {
            try
            {
                if (this->m_Configuration.GuestType != NanaBox::GuestType::Windows || this->m_VirtualMachinePaused)
                    throw winrt::hresult_invalid_argument(L"Live VSMB changes require a running Windows guest.");
                NanaBox::ValidatePlan9Shares(Configuration);
                this->m_Configuration.VirtualSmbShares = NanaBox::ReconcileVirtualSmbAdditions(
                    Current, Desired, NanaBox::EqualVirtualSmbShareName, SameProvider,
                    [&](auto const& Share)
                    {
                        if (this->m_VirtualSmbManifest.empty())
                            throw winrt::hresult_invalid_argument(L"Configure the first VSMB export while the VM is off.");
                        // Prepare the inventory entry before invoking HCS. Publish it only on success.
                        auto Entry = nlohmann::json{{"Name", Share.Name}, {"AutoMount", Share.AutoMount},
                            {"ReadOnly", Share.ReadOnly}, {"NoDirectmap", Share.NoDirectmap}};
                        auto Inventory = this->m_VirtualSmbManifest;
                        Inventory.push_back(std::move(Entry));
                        NanaBox::ComputeSystemAddVirtualSmbShare(this->m_VirtualMachine, Share);
                        this->m_VirtualSmbManifest = std::move(Inventory);
                    },
                    [&](auto const& Share, char const* Action)
                    {
                        auto Label = winrt::to_hstring(std::string(Action) + " VSMB share " + Share.Name);
                        if (std::string_view(Action) == "Add") Report(Label.c_str());
                        else if (std::string_view(Action) == "Limit")
                            Errors += std::wstring(Label.c_str()) + L": The VSMB share limit has been reached.\n";
                        else Errors += std::wstring(Label.c_str()) + L": Shut down the VM before removing or replacing a VSMB export.\n";
                    });
                for (auto& Entry : this->m_VirtualSmbManifest)
                    for (auto const& Share : this->m_Configuration.VirtualSmbShares)
                        if (Entry.at("Name") == Share.Name) Entry["AutoMount"] = Share.AutoMount;
            }
            catch (...)
            {
                Report(L"VSMB shares");
            }
            try { this->PublishPlan9Inventory(); }
            catch (...) { Report(L"Publish VSMB inventory"); }
        }
    }

}

nlohmann::json NanaBox::VirtualMachineRuntime::SaveConfigurationAndReload(
    std::string const& ExpectedConfigurationContent, nlohmann::json const& DesiredConfiguration)
{
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    RequireNoVirtualPciTransition();
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending || this->m_VirtualMachinePaused)
        throw winrt::hresult_error(E_PENDING,L"Live settings require a running, unpaused VM.");
    if (::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath) != ExpectedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if(nlohmann::json::parse(SerializeConfiguration(DeserializeConfiguration(ExpectedConfigurationContent)))!=
        nlohmann::json::parse(SerializeConfiguration(this->m_Configuration)))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Reload pending settings before saving live configuration.");
    auto desired=DeserializeConfiguration(DesiredConfiguration.dump());
    auto canonical=nlohmann::json::parse(SerializeConfiguration(desired));
    if(canonical!=DesiredConfiguration)
        throw winrt::hresult_invalid_argument(L"Provide the complete canonical settings document; unknown or noncanonical fields are not accepted.");
    // Keep owner identity and the working directory fixed during typed live saves.
    auto allowed=this->m_Configuration;
    allowed.Plan9Shares=desired.Plan9Shares;
    allowed.Gpu.LiveShareSource=desired.Gpu.LiveShareSource;
    allowed.DynamicMemory=desired.DynamicMemory;
    allowed.AutoMemoryReclaim=desired.AutoMemoryReclaim;
    if(nlohmann::json::parse(SerializeConfiguration(allowed))!=canonical ||
        !SameRunningHcsCreationOptions(this->m_Configuration,desired))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This live save supports memory and cache policies, read-only Plan9 additions, and GPU bridge source selection.");
    if(desired.GuestType!=GuestType::Linux)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This live save requires a Linux guest.");
    ValidatePlan9Shares(desired);
    for(auto const& current:this->m_Configuration.Plan9Shares)
    {
        auto found=std::find_if(desired.Plan9Shares.begin(),desired.Plan9Shares.end(),[&](auto const& share){return EqualPlan9ShareName(current,share);});
        if(found==desired.Plan9Shares.end() || MakeHcsPlan9Share(current)!=MakeHcsPlan9Share(*found) || current.AutoMount!=found->AutoMount)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This live save cannot remove or replace existing shares.");
    }
    for(auto const& share:desired.Plan9Shares)
    {
        bool existing=std::any_of(this->m_Configuration.Plan9Shares.begin(),this->m_Configuration.Plan9Shares.end(),[&](auto const& current){return EqualPlan9ShareName(current,share);});
        if(!existing&&!share.ReadOnly)throw winrt::hresult_invalid_argument(L"New live shares must be read-only.");
        ValidatePlan9HostDirectory(share);
    }
    auto pending=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");
    if(!pending.is_null())throw winrt::hresult_error(E_PENDING,L"Finish checkpoint work before saving live settings.");
    if(this->m_CheckpointArtifactRuntimeLease.empty())throw winrt::hresult_illegal_method_call(L"Restart this runtime before changing tracked references.");
    // Resolve the selected built-in source and validate its HCS document before publication.
    (void)MakeHcsConfiguration(desired);
    auto content=SerializeConfiguration(desired);
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,desired,CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath,content,&ExpectedConfigurationContent);
    }
    auto published=std::string("\xEF\xBB\xBF")+content;
    try
    {
        this->ReloadConfiguration(&published);
        return {{"Success",true},{"Saved",true},{"Applied",true},{"ActualConfiguration",nlohmann::json::parse(SerializeConfiguration(this->m_Configuration))}};
    }
    catch(...)
    {
        auto error=Mile::WinRT::ToHResultError();
        nlohmann::json result={{"Success",false},{"Saved",true},{"Applied",false},{"HResult",static_cast<std::uint32_t>(error.code())},
            {"Message",winrt::to_string(error.message())},{"ActualConfiguration",nlohmann::json::parse(SerializeConfiguration(this->m_Configuration))}};
        // Reload normally publishes reconciled actual devices even on partial
        // failure. If it failed earlier, replace only our unchanged desired
        // publication with the actual configuration, never a concurrent edit.
        try
        {
            auto actual=SerializeConfiguration(this->m_Configuration);
            auto current=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
            if(current==published)
            {
                CheckpointArtifactStore::Guard publication;
                RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,this->m_Configuration,CheckpointArtifactWorkingDirectory());
                ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath,actual,&published);
                this->m_PersistedConfigurationContent=std::string("\xEF\xBB\xBF")+actual;
                current=this->m_PersistedConfigurationContent;
            }
            result["ActualStatePersisted"]=current==std::string("\xEF\xBB\xBF")+actual;
        }
        catch(...){result["ActualStatePersisted"]=false;result["PersistenceError"]=winrt::to_string(Mile::WinRT::ToHResultError().message());}
        return result;
    }
}

void NanaBox::VirtualMachineRuntime::ReloadConfiguration(std::string const* ExpectedConfigurationContent)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    RequireNoVirtualPciTransition();
    auto checkpointPending=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");
    if (!checkpointPending.is_null() && checkpointPending.at("Payload").value("OnlineCapture",false))
        throw winrt::hresult_illegal_method_call(L"Recover the pending online checkpoint before changing device configuration.");
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (ExpectedConfigurationContent && Expected != *ExpectedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The desired configuration changed before live reload. Refresh it before applying changes.");
    auto Desired = NanaBox::DeserializeConfiguration(Expected);
    std::shared_ptr<HcsDynamicMemory> NewMemoryWorker;
    std::shared_ptr<GuestCacheReclaimController> NewCacheWorker;
    if (Desired.DynamicMemory.Enabled && !m_DynamicMemory)
        NewMemoryWorker = std::make_shared<HcsDynamicMemory>(Desired, winrt::guid(m_VirtualMachineGuid));
    if (Desired.AutoMemoryReclaim == AutoMemoryReclaimMode::DropCache && !m_CacheReclaim &&
        Desired.GuestType == GuestType::Linux && !Desired.WcowUtilityVm.Configured)
        NewCacheWorker = std::make_shared<GuestCacheReclaimController>(winrt::guid(m_VirtualMachineGuid));
    std::wstring Errors;
    this->ApplyDeviceConfiguration(Desired, Errors);
    this->m_Configuration.HasCheckpointSettings=Desired.HasCheckpointSettings;
    this->m_Configuration.CheckpointSettings=Desired.CheckpointSettings;
    // Presentation properties do not modify the compute system. A connection
    // frontend validates and applies them when initializing its own RDP client.
    this->m_Configuration.Keyboard = Desired.Keyboard;
    this->m_Configuration.EnhancedSession = Desired.EnhancedSession;
    auto& Video = this->m_Configuration.VideoMonitor;
    Video.DisableBasicSessionDpiScaling = Desired.VideoMonitor.DisableBasicSessionDpiScaling;
    Video.EnableDpiScalingValueOverride = Desired.VideoMonitor.EnableDpiScalingValueOverride;
    Video.OverriddenDpiScalingValue = Desired.VideoMonitor.OverriddenDpiScalingValue;
    Video.EnableContentResizing = Desired.VideoMonitor.EnableContentResizing;
    Video.ShowFullScreenModeConnectionBar = Desired.VideoMonitor.ShowFullScreenModeConnectionBar;
    auto PublishedConfiguration = m_Configuration;
    PublishedConfiguration.DynamicMemory = Desired.DynamicMemory;
    PublishedConfiguration.AutoMemoryReclaim = Desired.AutoMemoryReclaim;
    auto Actual = NanaBox::SerializeConfiguration(PublishedConfiguration);
    {
        CheckpointArtifactStore::Guard publication;
        RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,PublishedConfiguration,CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Actual, &Expected);
    }
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + Actual;
    if (NewMemoryWorker) m_DynamicMemory = std::move(NewMemoryWorker);
    if (m_DynamicMemory && m_Configuration.DynamicMemory != Desired.DynamicMemory)
        m_DynamicMemory->UpdatePolicy(Desired.DynamicMemory);
    m_Configuration.DynamicMemory = Desired.DynamicMemory;
    if (NewCacheWorker) m_CacheReclaim = std::move(NewCacheWorker);
    if (m_CacheReclaim) m_CacheReclaim->SetEnabled(Desired.AutoMemoryReclaim == AutoMemoryReclaimMode::DropCache);
    m_Configuration.AutoMemoryReclaim = Desired.AutoMemoryReclaim;
    if (!Errors.empty()) throw winrt::hresult_error(E_FAIL, winrt::hstring(Errors));
}
