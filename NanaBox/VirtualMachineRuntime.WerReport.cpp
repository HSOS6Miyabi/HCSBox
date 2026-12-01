// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "HcsWerReport.h"

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteHcsWerReportRequest(nlohmann::json const& request)
{
    HcsWerReports::ValidateRequest(request);
    if(!this->m_WerReport||this->m_VirtualMachineGuid.empty()||
        CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(this->m_VirtualMachineGuid))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"No retained crash-report owner exists for this runtime instance.");
    if(this->m_HcsTemplateTransition||this->m_HcsMigrationTransition||this->m_PowerTransitionPending)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    return this->m_WerReport->Execute(request);
}
