#pragma once

#include "ConfigurationManager.h"
#include "NativeScsiInventory.h"
#include "WcowUtilityVmAssets.h"
#include "MirroredNetworking.h"
#include "CheckpointPolicy.h"
#include "NativeCheckpointRequest.h"
#include "HcsOwnedProcessManager.h"
#include "HcsOwnedCloneManager.h"
#include "HcsOwnedMigrationManager.h"
#include "HcsGuestCrashManager.h"
#include "HcsWerReport.h"
#include "RuntimePresence.h"
#include "VirtualPciLiveManager.h"
#include <filesystem>
#include <optional>
#include <functional>
#include <memory>
#include <utility>
#include <set>

namespace NanaBox
{
    class NativeProductionSavedState;
    class HcsDynamicMemory;
    class GuestCacheReclaimController;
    enum class RuntimeStartReason { Normal, CheckpointContinuation };
    // The runtime owns HCS handles and only its own endpoints. A frontend
    // marshals exit notifications to its owner thread before cleaning up.
    class VirtualMachineRuntime
    {
    public:
        using ExitCallback = std::function<void(UINT_PTR)>;

        explicit VirtualMachineRuntime(std::wstring const& ConfigurationFilePath)
            : m_ConfigurationFilePath(ConfigurationFilePath) {}

        VirtualMachineRuntime(VirtualMachineRuntime const&) = delete;
        VirtualMachineRuntime& operator=(VirtualMachineRuntime const&) = delete;

        // Internal worker admission; the verifier receives the exact bytes used for cold boot.
        using ColdStartAdmission = std::function<void(std::string const&, VirtualMachineConfiguration const&)>;
        void Start(ExitCallback Exited, std::function<void(char const*)> Progress = {},
            RuntimeStartReason Reason = RuntimeStartReason::Normal, ColdStartAdmission const& VerifyColdStart = {});
        nlohmann::json ExecuteGuestToolMediaRequest(nlohmann::json const& request);
        std::optional<ScsiDeviceConfiguration> const& TemporaryGuestToolMedia() const noexcept
        { return m_GuestToolMedia; }
        void MountGuestToolMedia(std::filesystem::path const& iso);
        void EjectGuestToolMedia();
        void SetPaused(bool Paused);
        void SaveAndStop(std::function<void()> BeforeSave = {},
            std::function<void(winrt::hstring const&)> SaveOverride = {},std::function<void()> AfterPublish = {},
            std::function<void()> BeforeTerminate = {},std::function<void()> TerminateAccepted = {});
        nlohmann::json SaveConfigurationAndReload(std::string const& ExpectedConfigurationContent, nlohmann::json const& DesiredConfiguration);
        void ReloadConfiguration(std::string const* ExpectedConfigurationContent = nullptr);
        void RequestShutdown(std::function<void()> const& VerifyAdmission = {});
        void ForcePowerOff();
        void SetNetworkAdapterConnected(size_t Index, bool Connected);
        nlohmann::json ListNativeCheckpoints() const;
        nlohmann::json CaptureNativeCheckpoint(std::string const& Name, CheckpointPolicy const& Policy,
            ExitCallback Exited, std::function<void(char const*)> Progress = {},
            std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json RestoreNativeCheckpoint(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json RemoveNativeCheckpointLeaf(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json ExecuteNativeCheckpointRequest(nlohmann::json const& Request,ExitCallback Exited,
            std::function<void(char const*)> Progress = {});
        nlohmann::json InspectPendingProductionSave(std::string const& ExpectedRuntimeEpoch,std::uint64_t ExpectedRevision);
        nlohmann::json ReconcilePendingProductionSave(std::string const& ExpectedRuntimeEpoch,std::uint64_t ExpectedRevision,ExitCallback Exited, bool InspectOnly=false);
        bool AcceptExit(UINT_PTR Generation);
        bool CompleteRetainedExit();
        nlohmann::json ExecuteGuestProcessRequest(nlohmann::json const& Request);
        nlohmann::json ExecuteHcsCloneRequest(nlohmann::json const& Request);
        nlohmann::json ExecuteHcsMigrationRequest(nlohmann::json const& Request);
        nlohmann::json ExecuteGuestCrashRequest(nlohmann::json const& Request);
        nlohmann::json ExecuteVirtualPciRequest(nlohmann::json const& Request);
        bool HasVirtualPciTransition() const { return m_VirtualPciLive && m_VirtualPciLive->Frozen(); }
        void RequireNoVirtualPciTransition() const
        { if(HasVirtualPciTransition())throw winrt::hresult_error(E_PENDING,L"Settle the live Virtual PCI operation or end this exact runtime epoch before other mutations."); }
        bool HasAcceptedTerminationForCurrentEpoch() const noexcept
        { return m_TerminationAccepted && m_TerminationGeneration==m_VirtualMachineGeneration && m_TerminationRuntimeId==m_VirtualMachineGuid; }
        bool HasObservedCurrentEpochExit() const noexcept
        { return m_VirtualMachineGeneration && m_ExitedRuntimeGeneration==m_VirtualMachineGeneration && !m_VirtualMachineRunning; }
        void PrepareOwnedTerminationProof()
        {
            if(m_TerminationAccepted)throw winrt::hresult_error(E_PENDING,L"Await the accepted termination's original epoch exit before another native termination.");
            m_TerminationRuntimeId=m_VirtualMachineGuid;m_TerminationGeneration=m_VirtualMachineGeneration;
        }
        void ObserveOwnedTerminationAccepted(UINT_PTR generation) noexcept
        {
            if(m_TerminationGeneration==generation&&m_VirtualMachineGeneration==generation)
            {m_TerminationAccepted=true;m_PowerTransitionPending=true;}
        }
        nlohmann::json ExecuteHcsWerReportRequest(nlohmann::json const& Request);
        bool HasHcsTemplateTransition() const noexcept { return m_HcsTemplateTransition; }
        bool HasHcsMigrationTransition() const noexcept { return m_HcsMigrationTransition; }
        bool HasCommittedMigrationTarget() const noexcept { return m_MigrationManager&&m_MigrationManager->HasCommittedTarget(); }
        bool HasRetainedWerReport() const noexcept { return m_WerReport&&m_WerReport->HasRetainedReport(); }

        nlohmann::json const& VirtualPciAdmissionLedger() const noexcept { return m_VirtualPciAdmissionLedger; }
        nlohmann::json DynamicMemoryStatus() const;
        nlohmann::json CacheReclaimStatus() const;

        bool IsRunning() const noexcept { return m_VirtualMachineRunning; }
        bool IsPaused() const noexcept { return m_VirtualMachinePaused; }
        bool IsNetworkDevicePresent(std::string const& Id) const { return m_NetworkDeviceIds.count(Id) != 0; }
        std::uint32_t ActiveHcsSchemaMinor() const noexcept { return m_ActiveHcsSchemaMinor; }
        std::uint32_t NetworkAdmissionSchemaMinor() const noexcept { return m_NetworkAdmissionSchemaMinor; }
        bool IsPowerTransitionPending() const noexcept { return m_PowerTransitionPending || HasVirtualPciTransition(); }
        VirtualMachineConfiguration const& Configuration() const noexcept { return m_Configuration; }
        std::string const& RuntimeId() const noexcept { return m_VirtualMachineGuid; }
        UINT_PTR Generation() const noexcept { return m_VirtualMachineGeneration; }
        bool HasUnverifiedOnlineScsiPivot() const noexcept
        { return m_VirtualMachineRunning&&m_OnlineScsiPivotEvidence.AppliesTo(m_VirtualMachineGeneration); }

    protected:
        class DynamicMemoryTransition
        {
            VirtualMachineRuntime& Runtime;
        public:
            DynamicMemoryTransition(VirtualMachineRuntime& Runtime, bool RequireSettled);
            ~DynamicMemoryTransition();
            DynamicMemoryTransition(DynamicMemoryTransition const&) = delete;
        };
        void RefreshDynamicMemoryState();
        std::uint64_t SavedStateMemoryMiB() const;
        nlohmann::json CaptureProductionCheckpointWithContinuation(std::string const& Name,
            CheckpointPolicy const& Policy,std::string const& GuestKind,ExitCallback Exited,
            std::function<void(char const*)> Progress,std::optional<std::uint64_t> ExpectedRevision);
        void CleanupFailedProductionSaveTarget();
        void ApplyDeviceConfiguration(VirtualMachineConfiguration& Configuration, std::wstring& Errors);
        void PublishPlan9Inventory();
        void AttachNetworkAdapter(NetworkAdapterConfiguration& Adapter);
        void SetRetainedNetworkConnected(size_t Index, bool Connected);
        void ReleaseExitedResources();
        void RequireGuestToolMediaChange() const;
        struct GuestToolStage;
        std::shared_ptr<GuestToolStage> m_GuestToolStage;
        std::optional<ScsiDeviceConfiguration> m_GuestToolMedia;

        RuntimePresence m_Presence;
        std::wstring m_ConfigurationFilePath;
        NanaBox::VirtualMachineConfiguration m_Configuration;
        winrt::com_ptr<NanaBox::ComputeSystem> m_VirtualMachine;
        std::unique_ptr<WcowCreator::Assets> m_WcowAssets;
        std::unique_ptr<NanaBox::MirroredNetworking> m_MirroredNetworking;
        std::unique_ptr<NanaBox::Plan9MountManager> m_Plan9MountManager;
        std::unique_ptr<HcsWorkflows::OwnedProcessManager> m_ProcessManager;
        std::unique_ptr<HcsClones::OwnedCloneManager> m_CloneManager;
        std::unique_ptr<HcsMigration::OwnedMigrationManager> m_MigrationManager;
        std::unique_ptr<HcsGuestCrash::OwnedManager> m_GuestCrashManager;
        std::unique_ptr<VirtualPciLive::Manager> m_VirtualPciLive;
        std::shared_ptr<HcsWerReports::OwnerReport> m_WerReport;
        std::shared_ptr<NativeProductionSavedState> m_PendingProductionState;
        struct OnlineCheckpointThaw;
        std::shared_ptr<OnlineCheckpointThaw> m_OnlineCheckpointThaw;
        NativeScsiInventory::OnlinePivotEvidence m_OnlineScsiPivotEvidence;
        nlohmann::json RetryOnlineCheckpointThaw(std::string const& ExpectedEpoch,
            std::uint64_t ExpectedRevision);
        bool m_HcsTemplateTransition = false;
        bool m_HcsMigrationTransition = false;
        nlohmann::json m_Plan9Builtins = nlohmann::json::array();
        std::vector<Plan9ShareConfiguration> m_GpuBridgeShares;
        nlohmann::json m_VirtualSmbManifest = nlohmann::json::array();
        std::string m_VirtualMachineGuid;
        nlohmann::json m_VirtualPciAdmissionLedger;
        bool m_VirtualMachineRunning = false;
        bool m_VirtualMachinePaused = false;
        bool m_PowerTransitionPending = false;
        bool m_TerminationAccepted = false;
        UINT_PTR m_TerminationGeneration = 0;
        UINT_PTR m_ExitedRuntimeGeneration = 0;
        std::string m_TerminationRuntimeId;
        std::uint32_t m_ActiveHcsSchemaMinor = 1;
        std::uint32_t m_NetworkAdmissionSchemaMinor = 0;
        std::set<std::string> m_UnverifiedNetworkAdapters;
        std::set<std::string> m_NetworkDeviceIds;
        bool m_OwnsVmResources = false;
        UINT_PTR m_VirtualMachineGeneration = 0;
        winrt::handle m_VmMutex;
        std::string m_LockedVmName;
        HcsNamespaceIdentity m_LockedHcsIdentity;
        std::string m_PersistedConfigurationContent;
        std::string m_CheckpointArtifactRuntimeLease;
        std::shared_ptr<HcsDynamicMemory> m_DynamicMemory;
        std::shared_ptr<GuestCacheReclaimController> m_CacheReclaim;
        unsigned m_DynamicMemoryTransitions = 0;
    };
}
