// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <winsock2.h>
#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsHostedParentMutationGuard.h"
#include "HcsMigrationPeerEndpoint.h"
#include "HcsMigrationStorageProbe.h"
#include "HcsMigrationStorageGroup.h"
#include "NativeCheckpointCoordinator.h"
#include "Utils.h"

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteHcsMigrationRequest(nlohmann::json const& value)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    RequireNoVirtualPciTransition();
    auto request=HcsMigration::Parse(value);
    if(!m_VirtualMachine||m_VirtualMachineGuid.empty()||request.RuntimeId!=CanonicalNativeCheckpointId(m_VirtualMachineGuid))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the explicitly selected live migration source.");
    bool safeHardware=m_Configuration.VirtualPci.Devices.empty()&&m_Configuration.Gpu.AssignmentMode==GpuAssignmentMode::Disabled&&m_Configuration.AdditionalHcsSettings.empty()&&
        m_Configuration.NetworkAdapters.empty()&&!m_Configuration.MirroredNetworking&&m_Configuration.Plan9Shares.empty()&&
        m_Configuration.VirtualSmbShares.empty()&&m_Configuration.ComPorts.UefiConsole==UefiConsoleMode::Disabled&&
        m_Configuration.ComPorts.ComPort1.empty()&&m_Configuration.ComPorts.ComPort2.empty();
    for(auto const& disk:m_Configuration.ScsiDevices)if(disk.Type==ScsiDeviceType::PhysicalDevice)safeHardware=false;
    if(m_PowerTransitionPending||!NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null()||
        ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=m_PersistedConfigurationContent)safeHardware=false;
    if(!m_MigrationManager)m_MigrationManager=std::make_unique<HcsMigration::OwnedMigrationManager>(
        m_Configuration.HcsIdentity.KernelName(m_Configuration.Name),m_VirtualMachineGuid,m_Configuration.HcsIdentity.NamespaceId);
    auto acquirePeer=[&]() -> std::shared_ptr<HcsMigration::TargetLease>
    {
        auto matches=[&](HcsMigration::PeerBinding const& binding)
        {
            return binding.TargetId==request.TargetId&&binding.SessionId==request.SessionId&&
                binding.SourceRuntimeId==request.RuntimeId&&binding.SourceNamespaceId==m_Configuration.HcsIdentity.NamespaceId&&
                binding.SourceKernelId==m_Configuration.HcsIdentity.KernelName(m_Configuration.Name);
        };
        // Peer selection and identity come only from the protected machine store.
        auto enrollment=HcsMigration::PeerEnrollment::Load(request.TargetId);
        if(enrollment.Role()!="Source"||!matches(enrollment.Binding()))throw winrt::hresult_access_denied();
        auto lease=HcsMigration::ConnectEnrolledTarget(request.TargetId);
        if(!lease||!matches(lease->Binding())||lease->Binding().Describe()!=enrollment.Binding().Describe())
            throw winrt::hresult_access_denied();
        return lease;
    };
    try
    {
        auto result=m_MigrationManager->Execute(request,safeHardware,acquirePeer);
        m_HcsMigrationTransition=m_MigrationManager->HasSubmitted();
        if(request.Operation==HcsMigration::Action::Plan||request.Operation==HcsMigration::Action::Inspect)
        {
            result["SourceStorage"]={{"Version",1},{"Status","UnsupportedConfiguredStorage"},
                {"StateCutCaptured",false},{"StorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
            if(safeHardware&&!m_GuestToolMedia&&!m_HcsMigrationTransition&&!m_Configuration.VirtualPMem.Configured&&
                m_Configuration.HcsIdentity.HasKernelId())
            {
                try
                {
                    HcsMigration::StorageGroup::LocalProbe probe;
                    HcsMigration::StorageGroup::Owner owner{request.RuntimeId,
                        CanonicalNativeCheckpointId(m_Configuration.HcsIdentity.NamespaceId),
                        CanonicalNativeCheckpointId(m_Configuration.HcsIdentity.KernelId)};
                    result["SourceStorage"]=probe.Read(std::move(owner),m_Configuration,
                        m_ConfigurationFilePath,m_PersistedConfigurationContent).Diagnostic();
                }
                catch(...)
                {
                    // A configured dependency may be missing or inaccessible.
                    // Retain migration status and no mutable operation; never
                    // enumerate paths or exception strings in this report.
                    result["SourceStorage"]["Status"]="ConfiguredStorageUnavailable";
                    result["SourceStorage"]["HResult"]=static_cast<std::uint32_t>(winrt::to_hresult());
                }
            }
        }
        return result;
    }
    catch(...)
    {
        m_HcsMigrationTransition=m_MigrationManager->HasSubmitted();
        throw;
    }
}
