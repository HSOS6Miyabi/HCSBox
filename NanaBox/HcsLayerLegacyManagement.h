// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSGuard.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerLegacyCatalog.h"
#include "HcsLayerOverlayCatalog.h"
#include "HcsLayerOverlayDisk.h"

namespace NanaBox::HcsLayers
{
// Only the identity-pinned VHD mount primitive is shared with overlay leases.
// Legacy initialization/export never invokes an overlay or storage-filter API.
inline nlohmann::json ExecuteLegacy(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 16384 || Unsigned(input.at("Version")) != 1) throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool list = action == "HcsLayerLegacyLeaseList", create = action == "HcsLayerInitializeLegacyWritable",
        acquire = action == "HcsLayerAcquireLegacyLease", exportLayer = action == "HcsLayerExportLegacyWritable",
        release = action == "HcsLayerReleaseLegacyLease", recover = action == "HcsLayerRecoverLegacyLease";
    if (!list && !create && !acquire && !exportLayer && !release && !recover) throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && !(key == "ExpectedRevision" && !list) && !(key == "ConsumerId" && !list) &&
            !(key == "Id" && !list && !create) && !(key == "Confirmed" && (create || recover)) && !(key == "Folder" && exportLayer) &&
            !(key == "ExpectedOperationId" && recover) && !(create && (key == "DiskId" || key == "Parents" || key == "ExpectedDiskRevision" || key == "ExpectedLayerRevision")))
            throw winrt::hresult_invalid_argument();
    HostCpuGroups::RequireAdministrator();
    Store store;
    auto leases = LegacyCatalog::Read(store); auto layers = store.Read(); Catalog disks;
    auto diskPath = store.RootPath() / L"disks.json";
    if (::GetFileAttributesW(diskPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    { auto error = ::GetLastError(); if (error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(error)); }
    else disks = Catalog(Json::parse(RuntimeStorage::ReadProtectedText(diskPath, 4 * 1024 * 1024)));
    if (list) return {{"Version", 1}, {"Success", true}, {"Legacy", leases.Snapshot()}, {"Disks", disks.Snapshot()},
        {"Catalog", layers.Snapshot()}, {"Overlays", OverlayCatalog::Read(store).Snapshot()}, {"StorageRoot", winrt::to_string(store.RootPath().wstring())}};
    auto revision = Unsigned(input.at("ExpectedRevision"));
    if (revision != Unsigned(leases.Snapshot().at("Revision"))) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto owner = CanonicalNativeCheckpointId(input.at("ConsumerId").get<std::string>());
    if ((create || recover) && (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>()))
        throw winrt::hresult_invalid_argument(L"Confirm initialization or explicit recovery of this owned legacy writable disk.");
    Api api; auto capabilities = api.Capabilities();
    if (!capabilities.at("GetVhdMountPath").get<bool>() || (create && !capabilities.at("InitializeLegacyWritable").get<bool>()) ||
        (exportLayer && !capabilities.at("ExportLegacyWritable").get<bool>()))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"This host does not provide the requested managed legacy writable APIs.");
    Json before, item;
    std::string id;
    if (create)
    {
        if (Unsigned(input.at("ExpectedDiskRevision")) != Unsigned(disks.Snapshot().at("Revision")) ||
            Unsigned(input.at("ExpectedLayerRevision")) != Unsigned(layers.Snapshot().at("Revision"))) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto diskId = CanonicalNativeCheckpointId(input.at("DiskId").get<std::string>());
        RequireBaseOSUnreferenced(store, diskId, true);
        leases.RequireUnreferenced(diskId, true); OverlayCatalog::Read(store).RequireUnreferenced(diskId, true);
        Json selected;
        for (auto const& entry : disks.Snapshot().at("Layers")) if (entry.at("Id") == diskId) selected = entry;
        if (selected.is_null() || selected.at("Phase") != "Ready" || selected.at("Kind") != "Writable" ||
            !selected.at("References").empty() || !selected.at("Parents").empty()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto metadata = Json::parse(RuntimeStorage::ReadProtectedText(store.RootPath() /
            (std::wstring(winrt::to_hstring(diskId)) + L".disk.json"), 4096));
        if (metadata.size() != 5 || metadata.at("Version") != 1 || metadata.at("Id") != diskId ||
            !metadata.at("Formatted").is_boolean() || !metadata.at("Formatted").get<bool>()) throw winrt::hresult_invalid_argument(L"Choose an already formatted owned scratch disk.");
        (void)Unsigned(metadata.at("CapacityBytes"));
        id = HcsNamespaceIdentity::NewKernelId();
        item = {{"Id", id}, {"DiskId", diskId}, {"Parents", input.at("Parents")}, {"Owners", Json::array({owner})},
            {"Phase", "Pending"}, {"Stage", "Reserved"}, {"Operation", "Initialize"}, {"OperationId", HcsNamespaceIdentity::NewKernelId()},
            {"LastHResult", 0}, {"DiskIdentity", metadata.at("FileIdentity")}, {"DirectoryWitness", store.ReadWitness(diskId)},
            {"HiveWitness", nullptr}, {"MountPath", ""}, {"MountIdentity", ""}};
        auto prospective = leases; prospective.PublishRecord(item, revision);
    }
    else
    {
        id = CanonicalNativeCheckpointId(input.at("Id").get<std::string>()); before = leases.Find(id); item = before;
        auto& owners = item["Owners"]; auto found = std::find(owners.begin(), owners.end(), Json(owner));
        if (recover)
        {
            auto expected = CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>());
            if (item.at("OperationId") != expected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if ((item.at("Phase") != "Pending" && item.at("Phase") != "Uncertain") || owners.size() != 1 || found == owners.end())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Only the remaining owner can recover a failed legacy writable operation.");
        }
        else
        {
            if (item.at("Phase") != "Ready") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if (acquire)
            { if (found == owners.end()) { if (owners.size() >= 4096) throw winrt::hresult_invalid_argument(); owners.push_back(owner); } }
            else if (found == owners.end()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            else if (exportLayer && owners.size() != 1) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Release other consumers before exporting the writable layer.");
            else if (release && owners.size() > 1) owners.erase(found);
        }
    }
    std::vector<winrt::handle> parentPins;
    std::vector<Parent> parents;
    for (auto const& parent : item.at("Parents"))
    {
        auto parentId = parent.get<std::string>();
        RequireBaseOSLayerReadable(store, parentId); Json selected;
        for (auto const& entry : layers.Snapshot().at("Layers")) if (entry.at("Id") == parentId) selected = entry;
        if (selected.is_null() || selected.at("Phase") != "Ready" || selected.at("Kind") != "ReadOnly") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        parentPins.push_back(store.PinOwnedDirectory(store.ReadWitness(parentId)));
        parents.push_back({parentId, store.LayerPath(parentId).wstring()});
        CheckpointMaintenance::RequireDirectoryAllowed(parents.back().Path);
    }
    std::filesystem::path destination;
    std::vector<winrt::handle> destinationAncestors;
    winrt::handle destinationPin, hivePin;
    Json destinationWitness;
    if (exportLayer)
    {
        destination = CheckpointArtifacts::Canonical(Folder(input.at("Folder"))); store.ValidateExternalFolder(destination);
        destinationAncestors = CheckpointArtifacts::PinAncestors(destination); destinationPin = RuntimeStorage::RequireProtectedStorage(destination);
        CheckpointMaintenance::RequireDirectoryAllowed(destination.wstring());
        FILE_STANDARD_INFO info{}; FILE_ID_INFO stamp{};
        winrt::check_bool(::GetFileInformationByHandleEx(destinationPin.get(), FileStandardInfo, &info, sizeof(info)));
        winrt::check_bool(::GetFileInformationByHandleEx(destinationPin.get(), FileIdInfo, &stamp, sizeof(stamp)));
        if (!info.Directory || !std::filesystem::is_empty(destination)) throw winrt::hresult_invalid_argument(L"Choose an empty protected export directory.");
        auto identity = std::to_string(stamp.VolumeSerialNumber) + ":"; constexpr char hex[] = "0123456789abcdef";
        for (auto byte : stamp.FileId.Identifier) { identity += hex[byte >> 4]; identity += hex[byte & 15]; }
        destinationWitness = {{"Path", winrt::to_string(destination.wstring())}, {"DirectoryIdentity", identity}};
    }
    if (!item.at("HiveWitness").is_null()) hivePin = store.PinOwnedDirectory(item.at("HiveWitness"));
    auto hivePath = store.LayerPath(id).wstring();
    if (create || hivePin) CheckpointMaintenance::RequireDirectoryAllowed(hivePath);
    OverlayVolumePrivilege privilege;
    RequireBaseOSUnreferenced(store, item.at("DiskId").get<std::string>(), true);
    OverlayDisk disk(store, item.at("DirectoryWitness"), item.at("DiskIdentity").get<std::string>());
    if (create && disk.Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"An existing mounted disk cannot be enrolled as a legacy writable mount.");
    if (acquire) disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
    bool native = create || exportLayer || recover || (release && before.at("Owners").size() == 1);
    if (native && !create)
    {
        item["Phase"] = "Pending"; item["Operation"] = recover ? "Recover" : exportLayer ? "Export" : "Release";
        item["OperationId"] = HcsNamespaceIdentity::NewKernelId();
    }
    auto journalId = HcsNamespaceIdentity::NewKernelId();
    auto journalPath = store.RootPath() / (L"legacy." + std::wstring(winrt::to_hstring(journalId)) + L".json");
    Json journal{{"Version", 1}, {"JournalId", journalId}, {"Action", action}, {"ConsumerId", owner}, {"ExpectedRevision", revision},
        {"Before", before}, {"Intent", item}, {"DestinationWitness", destinationWitness}, {"Steps", Json::array()}};
    if (recover) journal["ExpectedOperationId"] = input.at("ExpectedOperationId");
    store.WriteMetadata(journalPath, journal);
    leases.PublishRecord(item, revision, create ? std::string() : before.at("OperationId").get<std::string>()); leases.Publish(store);
    auto persist = [&](std::string const& stage)
    {
        item["Stage"] = stage;
        leases.PublishRecord(item, Unsigned(leases.Snapshot().at("Revision")), item.at("OperationId").get<std::string>()); leases.Publish(store);
        journal["Steps"].push_back({{"Stage", stage}, {"Revision", leases.Snapshot().at("Revision")}, {"HiveWitness", item.at("HiveWitness")}});
        store.WriteMetadata(journalPath, journal);
    };
    HRESULT result = S_OK;
    if (native) try
    {
        if (create)
        {
            persist("HiveIntent");
            auto hiveWitness = store.CreateOwnedDirectory(id); hivePin = store.PinOwnedDirectory(hiveWitness);
            item["HiveWitness"] = std::move(hiveWitness); persist("HiveReady");
            persist("MountIntent"); disk.Attach(); disk.ObserveVolume(api, {}, {});
            item["MountPath"] = winrt::to_string(disk.MountPath()); item["MountIdentity"] = disk.MountIdentity(); persist("Mounted");
            persist("InitializeIntent");
            result = api.Initialize(hivePath, parents, disk.MountPath());
            journal["InitializeHResult"] = static_cast<std::uint32_t>(result); winrt::check_hresult(result);
            item["Phase"] = "Ready"; item["LastHResult"] = 0; persist("Initialized");
        }
        else if (exportLayer)
        {
            disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
            persist("ExportIntent"); result = api.Export(hivePath, destination.wstring(), parents, true, disk.MountPath());
            journal["ExportHResult"] = static_cast<std::uint32_t>(result); winrt::check_hresult(result);
            item["Phase"] = "Ready"; item["LastHResult"] = 0; persist("Initialized");
        }
        else if (!disk.Loaded())
        {
            if (!recover) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
            journal["ObservedUnloaded"] = true;
        }
        else
        {
            auto stage = item.at("Stage").get<std::string>();
            if (stage == "Reserved" || stage == "HiveIntent" || stage == "HiveReady")
                throw winrt::hresult_access_denied(L"No owned legacy disk mount intent exists for this attachment.");
            if (stage != "MountIntent")
            {
                disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>()); persist("DiskDetachIntent");
            }
            disk.Detach();
        }
    }
    catch (...)
    {
        result = Mile::WinRT::ToHResultError().code(); item["Phase"] = "Uncertain"; item["LastHResult"] = static_cast<std::uint32_t>(result);
        journal["NativeOrPublicationHResult"] = static_cast<std::uint32_t>(result);
        persist(item.at("Stage").get<std::string>());
    }
    if (native && !create && !exportLayer && SUCCEEDED(result))
    {
        // No deletion or implicit reinitialization. Retain hives and metadata;
        // only observed detached disks release their last owner and resources.
        item["Phase"] = "Released"; item["Owners"] = Json::array(); item["LastHResult"] = 0; persist("Detached");
    }
    journal["Final"] = item; journal["HResult"] = static_cast<std::uint32_t>(result); store.WriteMetadata(journalPath, journal);
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)}, {"LeaseId", id},
        {"OperationId", item.at("OperationId")}, {"JournalId", journalId}, {"NativeRequired", native}, {"Legacy", leases.Snapshot()},
        {"Disks", disks.Snapshot()}, {"Catalog", layers.Snapshot()}, {"Overlays", OverlayCatalog::Read(store).Snapshot()}};
}
} // namespace NanaBox::HcsLayers
