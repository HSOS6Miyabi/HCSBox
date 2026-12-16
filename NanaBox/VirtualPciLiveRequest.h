// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciConfiguration.h"
#include <string_view>

namespace NanaBox
{
    enum class VirtualPciLiveOperation { Add, Remove };
    struct VirtualPciLiveRequest
    {
        VirtualPciLiveOperation Operation = VirtualPciLiveOperation::Add;
        std::string InstanceId;
        std::optional<VirtualPciDeviceConfiguration> Device;
        std::uint64_t ExpectedRuntimeEpoch = 0;
        std::string ExpectedVmIdentity;
        // The remove target is captured from confirmed active state, not from
        // edited settings. It is a local precondition and never HCS Settings.
        std::optional<VirtualPciDeviceConfiguration> ExpectedActiveDevice;
    };
    // This is the owner's operation ledger, never host selection, an HCS
    // device inventory, guest enumeration, or proof of workload readiness.
    inline nlohmann::json DescribeVirtualPciSelection(std::string const& selected,
        VirtualPciConfiguration const& ledger, std::string const& unresolvedInstance, bool epochExited)
    {
        ValidateVirtualPciId(selected);
        char const* state = "NotInOwnerLedger";
        if (epochExited) state = "EpochExited";
        else if (selected == unresolvedInstance) state = "NativeOutcomeUnknown";
        else if (ledger.Devices.count(selected)) state = "RecordedInOwnerLedger";
        else
        {
            auto folded = VirtualPciFold(selected);
            if ((!unresolvedInstance.empty() && folded == VirtualPciFold(unresolvedInstance)))
                state = "InstanceSpellingMismatch";
            for (auto const& [id, device] : ledger.Devices)
                if (folded == VirtualPciFold(id)) { state = "InstanceSpellingMismatch"; break; }
        }
        // Do not duplicate the request's potentially large selection in the
        // response; ActiveDevices already carries the exact known key.
        return {{"State",state},{"HostSelection","NotQueried"},
            {"KernelDeviceReadback","NotQueried"},{"GuestDeviceReadback","NotQueried"},
            {"GuestWorkload","NotVerified"}};
    }
    // Publication is about the exact journal request, not every device
    // shown by the same owner. This is not device attachment evidence.
    inline char const* VirtualPciSelectedPublication(std::string_view selected,
        std::string_view journalInstance,std::string_view phase,bool journalPublicationPending) noexcept
    {
        if(selected.empty()||selected!=journalInstance)return nullptr;
        if(phase=="NativeSucceeded")return "ConfigurationCommitUnconfirmed";
        if(phase=="Committed")return journalPublicationPending?"FinalJournalPublicationUnconfirmed":"Committed";
        return nullptr;
    }

    // Pure request construction only. This function never submits HCS work.
    // An executor must bind epoch/VM ownership and readiness immediately before
    // dispatch, retain the operation through completion and reconcile afterwards.
    inline nlohmann::json MakeVirtualPciLiveRequest(VirtualPciLiveRequest const& value, std::uint32_t schemaMinor)
    {
        ValidateVirtualPciId(value.InstanceId);
        if (!value.ExpectedRuntimeEpoch || value.ExpectedVmIdentity.empty())
            throw std::invalid_argument("VirtualPci live request needs an owned VM identity and runtime epoch");
        if (schemaMinor < 3) throw std::invalid_argument("VirtualPci live requests require HCS schema 2.3");
        auto result = nlohmann::json{{"ResourcePath", "VirtualMachine/Devices/VirtualPci/" + value.InstanceId}};
        switch (value.Operation)
        {
        case VirtualPciLiveOperation::Add:
        {
            if (!value.Device) throw std::invalid_argument("VirtualPci Add needs a typed device");
            VirtualPciConfiguration check; check.Configured = true; check.Devices.emplace(value.InstanceId, *value.Device);
            if (ValidateVirtualPci(check) > schemaMinor) throw std::invalid_argument("VirtualPci live device exceeds negotiated HCS schema");
            result["RequestType"] = "Add"; result["Settings"] = MakeHcsVirtualPciDevice(*value.Device); break;
        }
        case VirtualPciLiveOperation::Remove:
            if (value.Device) throw std::invalid_argument("VirtualPci Remove must omit Settings");
            result["RequestType"] = "Remove"; break;
        default: throw std::invalid_argument("Unsupported VirtualPci operation");
        }
        return result;
    }
    inline nlohmann::json PlanVirtualPciLiveRequest(VirtualPciLiveRequest const& request,
        VirtualPciConfiguration const& confirmedActive, std::string const& ownedVm,
        std::uint64_t currentEpoch, std::uint32_t negotiatedMinor)
    {
        (void)ValidateVirtualPci(confirmedActive);
        if (ownedVm != request.ExpectedVmIdentity || !currentEpoch || currentEpoch != request.ExpectedRuntimeEpoch)
            throw std::invalid_argument("VirtualPci live request belongs to a stale VM runtime");
        auto target = confirmedActive.Devices.end();
        for (auto it = confirmedActive.Devices.begin(); it != confirmedActive.Devices.end(); ++it)
            if (VirtualPciFold(it->first) == VirtualPciFold(request.InstanceId)) target = it;
        auto result = MakeVirtualPciLiveRequest(request, negotiatedMinor);
        if (request.Operation == VirtualPciLiveOperation::Add)
        {
            if (target != confirmedActive.Devices.end() || request.ExpectedActiveDevice)
                throw std::invalid_argument("VirtualPci Add instance already exists or has an invalid remove precondition");
            auto candidate = confirmedActive; candidate.Configured = true;
            candidate.Devices.emplace(request.InstanceId, *request.Device);
            (void)ValidateVirtualPci(candidate);
        }
        else
        {
            if (target == confirmedActive.Devices.end() || !request.ExpectedActiveDevice || target->first != request.InstanceId ||
                MakeHcsVirtualPciDevice(target->second) != MakeHcsVirtualPciDevice(*request.ExpectedActiveDevice))
                throw std::invalid_argument("VirtualPci Remove target differs from confirmed active state");
        }
        return result;
    }
}
