// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSWorkflow.h"
#include "HcsLayerLegacyCatalog.h"

namespace NanaBox::HcsLayers
{
inline char const* BaseOSOperationName(BaseOS::Operation action)
{
    switch (action)
    {
    case BaseOS::Operation::SetupLayer: return "SetupLayer";
    case BaseOS::Operation::SetupVolume: return "SetupVolume";
    case BaseOS::Operation::GetMountPath: return "GetMountPath";
    }
    throw winrt::hresult_invalid_argument();
}
inline char const* BaseOSRecordPhase(BaseOS::Phase phase)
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
inline nlohmann::json SerializeBaseOSRecord(BaseOS::Record const& record)
{
    BaseOS::ValidateRecord(record);
    auto const& proof = record.Resources;
    return {{"Version", 1}, {"Revision", record.Revision}, {"OperationId", record.OperationId},
        {"Operation", BaseOSOperationName(record.Action)}, {"Phase", BaseOSRecordPhase(record.State)},
        {"HResult", record.HResult},
        {"Options", {{"VirtualMachine", record.Settings.VirtualMachine},
            {"DisableCiCacheOptimization", record.Settings.DisableCiCacheOptimization},
            {"SkipUpdateBcdForBoot", record.Settings.SkipUpdateBcdForBoot}}},
        {"Resources", {{"LayerId", proof.LayerId}, {"DiskId", proof.DiskId}, {"OwnerId", proof.OwnerId},
            {"LayerDirectoryIdentity", proof.LayerDirectoryIdentity}, {"DiskDirectoryIdentity", proof.DiskDirectoryIdentity},
            {"DiskFileIdentity", proof.DiskFileIdentity}, {"LayerRevision", proof.LayerRevision},
            {"DiskRevision", proof.DiskRevision}, {"Unmounted", proof.Unmounted},
            {"MountLeaseId", proof.MountLeaseId}, {"MountIdentity", proof.MountIdentity},
            {"MountRevision", proof.MountRevision}}}};
}
inline BaseOS::Record ParseBaseOSRecord(nlohmann::json const& value)
{
    if (!value.is_object() || value.size() != 8 || value.dump().size() > 16384 ||
        Unsigned(value.at("Version")) != 1) throw winrt::hresult_invalid_argument();
    BaseOS::Record record;
    auto canonicalId = [](nlohmann::json const& id)
    {
        auto text = id.get<std::string>();
        if (CanonicalNativeCheckpointId(text) != text) throw winrt::hresult_invalid_argument();
        return text;
    };
    record.OperationId = canonicalId(value.at("OperationId"));
    record.Revision = Unsigned(value.at("Revision"));
    auto result = Unsigned(value.at("HResult"));
    if (result > UINT32_MAX) throw winrt::hresult_invalid_argument();
    record.HResult = static_cast<std::uint32_t>(result);
    auto operation = value.at("Operation").get<std::string>();
    if (operation == "SetupLayer") record.Action = BaseOS::Operation::SetupLayer;
    else if (operation == "SetupVolume") record.Action = BaseOS::Operation::SetupVolume;
    else if (operation == "GetMountPath") record.Action = BaseOS::Operation::GetMountPath;
    else throw winrt::hresult_invalid_argument();
    auto phase = value.at("Phase").get<std::string>();
    if (phase == "Reserved") record.State = BaseOS::Phase::Reserved;
    else if (phase == "NativeIntent") record.State = BaseOS::Phase::NativeIntent;
    else if (phase == "NativeComplete") record.State = BaseOS::Phase::NativeComplete;
    else if (phase == "Ready") record.State = BaseOS::Phase::Ready;
    else if (phase == "Uncertain") record.State = BaseOS::Phase::Uncertain;
    else throw winrt::hresult_invalid_argument();
    auto const& options = value.at("Options");
    if (!options.is_object() || options.size() != 3) throw winrt::hresult_invalid_argument();
    record.Settings.VirtualMachine = options.at("VirtualMachine").get<bool>();
    record.Settings.DisableCiCacheOptimization = options.at("DisableCiCacheOptimization").get<bool>();
    record.Settings.SkipUpdateBcdForBoot = options.at("SkipUpdateBcdForBoot").get<bool>();
    auto const& resources = value.at("Resources");
    if (!resources.is_object() || resources.size() != 12) throw winrt::hresult_invalid_argument();
    auto& proof = record.Resources;
    proof.LayerId = canonicalId(resources.at("LayerId")); proof.DiskId = canonicalId(resources.at("DiskId"));
    proof.OwnerId = canonicalId(resources.at("OwnerId"));
    for (auto key : {"LayerDirectoryIdentity", "DiskDirectoryIdentity", "DiskFileIdentity"})
        LegacyCatalog::Identity(resources.at(key));
    proof.LayerDirectoryIdentity = resources.at("LayerDirectoryIdentity").get<std::string>();
    proof.DiskDirectoryIdentity = resources.at("DiskDirectoryIdentity").get<std::string>();
    proof.DiskFileIdentity = resources.at("DiskFileIdentity").get<std::string>();
    proof.LayerRevision = Unsigned(resources.at("LayerRevision"));
    proof.DiskRevision = Unsigned(resources.at("DiskRevision"));
    proof.Unmounted = resources.at("Unmounted").get<bool>();
    proof.MountLeaseId = resources.at("MountLeaseId").get<std::string>();
    proof.MountIdentity = resources.at("MountIdentity").get<std::string>();
    proof.MountRevision = Unsigned(resources.at("MountRevision"));
    if (!proof.MountLeaseId.empty())
    {
        (void)canonicalId(resources.at("MountLeaseId")); LegacyCatalog::Identity(resources.at("MountIdentity"));
    }
    BaseOS::ValidateRecord(record);
    // Exact normalized reconstruction rejects unknown keys and prevents accepting
    // a future schema's evidence with today's authorization interpretation.
    if (SerializeBaseOSRecord(record) != value) throw winrt::hresult_invalid_argument();
    return record;
}
} // namespace NanaBox::HcsLayers
