// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsGuestCrashManager.h"
#include "NativeCheckpointCoordinator.h"
#include "Utils.h"

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteGuestCrashRequest(nlohmann::json const& value)
{
    DynamicMemoryTransition MemoryTransition(*this, true);
    RequireNoVirtualPciTransition();
    auto request=HcsGuestCrash::Parse(value);
    if(!m_VirtualMachine||m_VirtualMachineGuid.empty()||request.RuntimeId!=CanonicalNativeCheckpointId(m_VirtualMachineGuid))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the exact live guest before diagnosis.");
    if(m_HcsTemplateTransition||m_HcsMigrationTransition||m_PowerTransitionPending||
        !NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null())
        throw winrt::hresult_error(E_PENDING,L"Finish template, migration, checkpoint and power transitions before guest crash diagnosis.");
    if(request.Operation==HcsGuestCrash::Action::Crash&&(!m_VirtualMachineRunning||m_VirtualMachinePaused||
        ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=m_PersistedConfigurationContent))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh an unchanged running guest before confirming a crash.");
    if(!m_GuestCrashManager)m_GuestCrashManager=std::make_unique<HcsGuestCrash::OwnedManager>(
        m_Configuration.HcsIdentity.KernelName(m_Configuration.Name),m_VirtualMachineGuid,m_Configuration.HcsIdentity.NamespaceId);
    return m_GuestCrashManager->Execute(request);
}
