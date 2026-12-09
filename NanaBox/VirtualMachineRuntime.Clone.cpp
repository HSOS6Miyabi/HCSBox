// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsHostedParentMutationGuard.h"
#include "HcsOwnedCloneManager.h"
#include "NativeCheckpointCoordinator.h"
#include "Utils.h"

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteHcsCloneRequest(nlohmann::json const& value)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    HostedSystems::ParentMutationGuard hostedMutation(this->m_Configuration,this->m_ConfigurationFilePath);
    RequireNoVirtualPciTransition();
    auto request=HcsClones::Parse(value);
    if(!m_VirtualMachine||m_VirtualMachineGuid.empty()||request.RuntimeId!=CanonicalNativeCheckpointId(m_VirtualMachineGuid))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the explicitly selected live managed source.");
    auto requireNewSubmission=[&]()
    {
        if(m_PowerTransitionPending)throw winrt::hresult_error(E_PENDING,L"The source is changing power state.");
        if(!NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null())
            throw winrt::hresult_error(E_PENDING,L"Recover the pending checkpoint before preparing a clone template.");
        if(::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=m_PersistedConfigurationContent)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the source configuration before saving a clone template.");
    };
    bool safeHardware=m_Configuration.VirtualPci.Devices.empty()&&m_Configuration.Gpu.AssignmentMode==GpuAssignmentMode::Disabled&&m_Configuration.AdditionalHcsSettings.empty();
    for(auto const& disk:m_Configuration.ScsiDevices)if(disk.Type==ScsiDeviceType::PhysicalDevice)safeHardware=false;
    if(m_PowerTransitionPending||!NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null())safeHardware=false;
    if(!m_CloneManager)m_CloneManager=std::make_unique<HcsClones::OwnedCloneManager>(
        m_Configuration.HcsIdentity.KernelName(m_Configuration.Name),m_VirtualMachineGuid,m_Configuration.HcsIdentity.NamespaceId);
    try
    {
        auto result=m_CloneManager->Execute(request,safeHardware,requireNewSubmission);
        if(m_CloneManager->HasSubmitted())m_HcsTemplateTransition=true;
        return result;
    }
    catch(...)
    {
        if(m_CloneManager->HasSubmitted())m_HcsTemplateTransition=true;
        throw;
    }
}
