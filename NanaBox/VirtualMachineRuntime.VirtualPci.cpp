// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "VirtualPciLiveManager.h"
#include "VirtualPciForcePower.h"
#include "NativeCheckpointCoordinator.h"
#include "Utils.h"

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteVirtualPciRequest(nlohmann::json const& request)
{
    VirtualPciLive::Validate(request);auto action=request.at("Action").get<std::string>();
    DynamicMemoryTransition MemoryTransition(*this, action != "Inspect" && action != "ForcePowerOff");
    if(!m_VirtualMachine||m_VirtualMachineGuid.empty()||!m_OwnsVmResources)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"Virtual PCI work requires the exact owned runtime.");
    FILETIME created{},exited{},kernel{},user{};
    winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exited,&kernel,&user));
    auto owner=nlohmann::json{{"RuntimeId",CanonicalNativeCheckpointId(m_VirtualMachineGuid)},
        {"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime},
        {"Generation",m_VirtualMachineGeneration}};
    auto inspectResult=[&](nlohmann::json result)
    {result["OwnerInstance"]=owner;result["TerminationAcceptedForEpoch"]=HasAcceptedTerminationForCurrentEpoch();result["EpochExitProven"]=HasObservedCurrentEpochExit();return result;};
    if(action=="Inspect"&&HasObservedCurrentEpochExit())
    {
        auto result=inspectResult({{"Version",1},{"Success",true},{"RuntimeId",CanonicalNativeCheckpointId(m_VirtualMachineGuid)},
            {"VmIdentity",m_Configuration.HcsIdentity.KernelName(m_Configuration.Name)},{"Epoch",m_VirtualMachineGeneration},
            {"Phase","EpochExited"},{"Frozen",false},{"RequestId",""},{"ActiveDevices",nlohmann::json::object()},{"GuestReadiness","NotVerified"}});
        if(request.contains("InstanceId"))
            result["SelectedDeviceEvidence"]=DescribeVirtualPciSelection(request.at("InstanceId").get<std::string>(),{}, {},true);
        return result;
    }
    if(action=="Inspect"&&m_VirtualPciLive)return inspectResult(m_VirtualPciLive->Execute(request));
    if(action=="ForcePowerOff")
    {
        if(!m_VirtualMachineRunning&&!HasObservedCurrentEpochExit())
            throw winrt::hresult_error(E_PENDING,L"The original epoch has no accepted exit proof; its PCI fence cannot be retired.");
        bool forceAttempted=false;
        try
        {
            auto result=VirtualPciLive::RequestEpochForcePowerOff(request,m_VirtualMachineGuid,
                m_Configuration.HcsIdentity.KernelName(m_Configuration.Name),m_VirtualMachineGeneration,owner,
                m_OwnsVmResources,m_VirtualMachineRunning,HasAcceptedTerminationForCurrentEpoch(),HasVirtualPciTransition(),
                [this,&forceAttempted](){forceAttempted=true;this->ForcePowerOff();});
            result["TerminationAcceptedForEpoch"]=HasAcceptedTerminationForCurrentEpoch();
            if(result.at("EpochExitProven").get<bool>())m_VirtualPciLive.reset();
            return result;
        }
        catch(winrt::hresult_error const& error)
        {
            if(!forceAttempted||!HasAcceptedTerminationForCurrentEpoch())throw;
            return {{"Version",1},{"Success",false},{"RuntimeId",m_VirtualMachineGuid},{"OwnerInstance",owner},
                {"Epoch",m_VirtualMachineGeneration},{"TerminationAcceptedForEpoch",true},{"EpochExitProven",false},
                {"RetireFence",false},{"PciSubmissionCancelled",false},{"TerminationWaitOrPublicationHResult",static_cast<std::uint32_t>(error.code())},
                {"Error",winrt::to_string(error.message())},{"Recovery","Termination was accepted for this owner epoch. Await its exit; do not submit Terminate again."}};
        }
    }
    if(m_HcsTemplateTransition||m_HcsMigrationTransition||m_PowerTransitionPending||
        !NativeCheckpointCoordinator(m_ConfigurationFilePath).List().at("PendingOperation").is_null())
        throw winrt::hresult_error(E_PENDING,L"Finish checkpoint, migration and power transitions before Virtual PCI work.");
    if((action=="Add"||action=="Remove")&&(!m_VirtualMachineRunning||m_VirtualMachinePaused||
        ::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath)!=m_PersistedConfigurationContent))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh an unchanged running VM before live PCI changes.");
    if(!m_VirtualPciLive)m_VirtualPciLive=std::make_unique<VirtualPciLive::Manager>(
        m_Configuration.HcsIdentity.KernelName(m_Configuration.Name),m_VirtualMachineGuid,m_Configuration.HcsIdentity.NamespaceId,
        m_VirtualMachineGeneration,m_ActiveHcsSchemaMinor,m_Configuration.VirtualPci,
        [this](VirtualPciConfiguration const& target)
        {
            auto updated=m_Configuration;updated.VirtualPci=target;
            auto text=SerializeConfiguration(updated);auto published=std::string("\xEF\xBB\xBF")+text;
            auto current=::ReadAllTextFromUtf8TextFile(m_ConfigurationFilePath);
            if(current!=published)
            {
                if(current!=m_PersistedConfigurationContent)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"HCS completed; configuration changed elsewhere. Restore the captured configuration or end this epoch before metadata settlement. Native work will not be replayed.");
                ::WriteAllTextToUtf8TextFile(m_ConfigurationFilePath,text,&m_PersistedConfigurationContent);
            }
            m_Configuration=std::move(updated);m_PersistedConfigurationContent=std::move(published);
        });
    return inspectResult(m_VirtualPciLive->Execute(request));
}
