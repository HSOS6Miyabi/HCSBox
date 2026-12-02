// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsLayerBaseOSWorkflow.h"

namespace NanaBox::HcsLayers
{
inline BaseOS::Request ParseBaseOS(nlohmann::json const& value)
{
    if (!value.is_object() || value.dump().size() > 8192 || Unsigned(value.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = value.at("Action").get<std::string>();
    BaseOS::Request request;
    if (action == "HcsLayerSetupBaseOSLayer") request.Action = BaseOS::Operation::SetupLayer;
    else if (action == "HcsLayerSetupBaseOSVolume") request.Action = BaseOS::Operation::SetupVolume;
    else if (action == "HcsLayerGetVhdMountPath") request.Action = BaseOS::Operation::GetMountPath;
    else throw winrt::hresult_invalid_argument();
    bool mounted = request.Action != BaseOS::Operation::SetupLayer;
    bool setup = request.Action != BaseOS::Operation::GetMountPath;
    for (auto const& [key, field] : value.items())
        if (key != "Version" && key != "Action" && key != "Id" && key != "VirtualDiskId" &&
            key != "OwnerId" && key != "ExpectedRevision" && key != "ExpectedDiskRevision" &&
            !(mounted && (key == "MountLeaseId" || key == "ExpectedMountRevision")) &&
            !(setup && (key == "Confirmed" || key == "Options")))
            throw winrt::hresult_invalid_argument();
    request.LayerId = CanonicalNativeCheckpointId(value.at("Id").get<std::string>());
    request.DiskId = CanonicalNativeCheckpointId(value.at("VirtualDiskId").get<std::string>());
    request.OwnerId = CanonicalNativeCheckpointId(value.at("OwnerId").get<std::string>());
    request.ExpectedLayerRevision = Unsigned(value.at("ExpectedRevision"));
    request.ExpectedDiskRevision = Unsigned(value.at("ExpectedDiskRevision"));
    if (request.LayerId == request.DiskId) throw winrt::hresult_invalid_argument();
    if (mounted)
    {
        request.MountLeaseId = CanonicalNativeCheckpointId(value.at("MountLeaseId").get<std::string>());
        request.ExpectedMountRevision = Unsigned(value.at("ExpectedMountRevision"));
    }
    if (setup)
    {
        if (!value.at("Confirmed").is_boolean() || !value.at("Confirmed").get<bool>())
            throw winrt::hresult_invalid_argument(L"Confirm setup of the selected managed base OS layer and VHD.");
        if (value.contains("Options"))
        {
            auto const& options = value.at("Options");
            if (!options.is_object()) throw winrt::hresult_invalid_argument();
            for (auto const& [key, field] : options.items())
            {
                if (!field.is_boolean()) throw winrt::hresult_invalid_argument();
                if (key == "VirtualMachine") request.Settings.VirtualMachine = field.get<bool>();
                else if (key == "DisableCiCacheOptimization") request.Settings.DisableCiCacheOptimization = field.get<bool>();
                else if (key == "SkipUpdateBcdForBoot") request.Settings.SkipUpdateBcdForBoot = field.get<bool>();
                else throw winrt::hresult_invalid_argument();
            }
        }
    }
    return request;
}
inline char const* BaseOSPhase(BaseOS::Phase phase)
{
    switch (phase)
    {
    case BaseOS::Phase::Reserved: return "Reserved";
    case BaseOS::Phase::NativeIntent: return "NativeIntent";
    case BaseOS::Phase::NativeComplete: return "NativeComplete";
    case BaseOS::Phase::Ready: return "Ready";
    case BaseOS::Phase::Uncertain: return "Uncertain";
    }
    throw winrt::hresult_invalid_argument();
}
// Executable request boundary for an installed managed Effects adapter. The
// default administrative dispatcher must remain fail-closed until that adapter
// atomically guards layer/disk/mount references against every existing consumer.
inline nlohmann::json ExecuteBaseOS(nlohmann::json const& value, BaseOS::Effects& effects)
{
    auto request = ParseBaseOS(value);
    auto result = BaseOS::Execute(effects, request);
    nlohmann::json output{{"Version", 1}, {"Success", result.Success}, {"Supported", result.Supported},
        {"HResult", result.Output.HResult}, {"ResourcesRetained", result.ResourcesRetained},
        {"LayerId", request.LayerId}, {"DiskId", request.DiskId}, {"OwnerId", request.OwnerId},
        {"OperationId", result.Ledger.OperationId}, {"Revision", result.Ledger.Revision},
        {"Phase", result.Supported ? BaseOSPhase(result.Ledger.State) : "NotStarted"}};
    if (request.Action == BaseOS::Operation::GetMountPath && result.Success)
        output["MountedVolume"] = {{"Path", winrt::to_string(result.Output.MountPath)},
            {"LeaseId", result.Ledger.Resources.MountLeaseId}, {"Identity", result.Ledger.Resources.MountIdentity},
            {"InformationalOnly", true}};
    return output;
}
inline nlohmann::json RecoverBaseOS(nlohmann::json const& value, BaseOS::Effects& effects)
{
    if (!value.is_object() || value.size() != 6 || value.dump().size() > 8192 ||
        Unsigned(value.at("Version")) != 1 || value.at("Action") != "HcsLayerRecoverBaseOS")
        throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : value.items())
        if (key != "Version" && key != "Action" && key != "OperationId" && key != "OwnerId" &&
            key != "ExpectedRevision" && key != "Confirmed") throw winrt::hresult_invalid_argument();
    BaseOS::RecoveryRequest request;
    request.OperationId = CanonicalNativeCheckpointId(value.at("OperationId").get<std::string>());
    request.OwnerId = CanonicalNativeCheckpointId(value.at("OwnerId").get<std::string>());
    request.ExpectedRevision = Unsigned(value.at("ExpectedRevision"));
    if (!value.at("Confirmed").is_boolean()) throw winrt::hresult_invalid_argument();
    request.Confirmed = value.at("Confirmed").get<bool>();
    auto result = BaseOS::Recover(effects, request);
    return {{"Version", 1}, {"Success", result.Success}, {"HResult", result.Output.HResult},
        {"ResourcesRetained", result.ResourcesRetained}, {"OperationId", result.Ledger.OperationId},
        {"LayerId", result.Ledger.Resources.LayerId}, {"DiskId", result.Ledger.Resources.DiskId},
        {"OwnerId", result.Ledger.Resources.OwnerId}, {"Revision", result.Ledger.Revision},
        {"Phase", BaseOSPhase(result.Ledger.State)}};
}
} // namespace NanaBox::HcsLayers
