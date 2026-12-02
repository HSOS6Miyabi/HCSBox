// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSGuard.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerOverlayCatalog.h"
#include "HcsLayerOverlayDisk.h"
#include "HcsLayerLegacyCatalog.h"

namespace NanaBox::HcsLayers
{
inline nlohmann::json ExecuteOverlay(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 16384 || Unsigned(input.at("Version")) != 1) throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool list = action == "HcsLayerOverlayList", create = action == "HcsLayerCreateOverlayLease",
        acquire = action == "HcsLayerAcquireOverlayLease", recover = action == "HcsLayerRecoverOverlayLease",
        release = action == "HcsLayerReleaseOverlayLease";
    if (!list && !create && !acquire && !recover && !release) throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && !(key == "ExpectedRevision" && !list) &&
            !(key == "ConsumerId" && !list) && !(key == "Id" && !list && !create) &&
            !(create && (key == "DiskId" || key == "Parents" || key == "FilterType" || key == "ExpectedDiskRevision" || key == "ExpectedLayerRevision")) &&
            !(recover && (key == "ExpectedOperationId" || key == "Confirmed"))) throw winrt::hresult_invalid_argument();
    HostCpuGroups::RequireAdministrator();
    Store store;
    auto overlays = OverlayCatalog::Read(store);
    auto layers = store.Read();
    Catalog disks;
    auto diskPath = store.RootPath() / L"disks.json";
    if (::GetFileAttributesW(diskPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        auto error = ::GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    else disks = Catalog(Json::parse(RuntimeStorage::ReadProtectedText(diskPath, 4 * 1024 * 1024)));
    if (list) return {{"Version", 1}, {"Success", true}, {"Overlays", overlays.Snapshot()},
        {"Disks", disks.Snapshot()}, {"Catalog", layers.Snapshot()}, {"StorageRoot", winrt::to_string(store.RootPath().wstring())}};
    auto revision = Unsigned(input.at("ExpectedRevision"));
    if (revision != Unsigned(overlays.Snapshot().at("Revision"))) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto consumer = CanonicalNativeCheckpointId(input.at("ConsumerId").get<std::string>());
    if (recover && (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>()))
        throw winrt::hresult_invalid_argument(L"Confirm recovering the overlay and detaching its owned scratch disk.");
    Api api;
    auto capabilities = api.Capabilities();
    if (!capabilities.at("AttachOverlayFilter").get<bool>() || !capabilities.at("DetachOverlayFilter").get<bool>() ||
        !capabilities.at("GetVhdMountPath").get<bool>())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"This host does not provide the managed overlay APIs.");
    Json before, item;
    std::string id;
    if (create)
    {
        if (Unsigned(input.at("ExpectedDiskRevision")) != Unsigned(disks.Snapshot().at("Revision")) ||
            Unsigned(input.at("ExpectedLayerRevision")) != Unsigned(layers.Snapshot().at("Revision")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto diskId = CanonicalNativeCheckpointId(input.at("DiskId").get<std::string>());
        RequireBaseOSUnreferenced(store, diskId, true);
        overlays.RequireUnreferenced(diskId, true);
        LegacyCatalog::Read(store).RequireUnreferenced(diskId, true);
        Json selected;
        for (auto const& entry : disks.Snapshot().at("Layers")) if (entry.at("Id") == diskId) selected = entry;
        if (selected.is_null() || selected.at("Phase") != "Ready" || selected.at("Kind") != "Writable" ||
            !selected.at("References").empty() || !selected.at("Parents").empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Choose an unreferenced ready scratch disk.");
        auto metadata = Json::parse(RuntimeStorage::ReadProtectedText(store.RootPath() /
            (std::wstring(winrt::to_hstring(diskId)) + L".disk.json"), 4096));
        if (metadata.size() != 5 || metadata.at("Version") != 1 || metadata.at("Id") != diskId ||
            !metadata.at("Formatted").is_boolean() || !metadata.at("Formatted").get<bool>())
            throw winrt::hresult_invalid_argument(L"Format the owned scratch disk before creating an overlay lease.");
        (void)Unsigned(metadata.at("CapacityBytes"));
        id = HcsNamespaceIdentity::NewKernelId();
        item = {{"Id", id}, {"DiskId", diskId}, {"Parents", input.at("Parents")}, {"Owners", Json::array({consumer})},
            {"FilterType", input.at("FilterType")}, {"Phase", "Pending"}, {"Stage", "Reserved"}, {"Operation", "Acquire"},
            {"OperationId", HcsNamespaceIdentity::NewKernelId()}, {"LastHResult", 0}, {"DiskIdentity", metadata.at("FileIdentity")},
            {"DirectoryWitness", store.ReadWitness(diskId)}, {"MountPath", ""}, {"MountIdentity", ""}};
        // Validate the complete prospective record before reading its parents.
        OverlayCatalog prospective = overlays; prospective.Add(item, revision);
    }
    else
    {
        id = CanonicalNativeCheckpointId(input.at("Id").get<std::string>());
        before = overlays.Find(id); item = before;
        auto& owners = item["Owners"];
        auto owner = std::find(owners.begin(), owners.end(), Json(consumer));
        if (recover)
        {
            auto expected = CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>());
            if (item.at("OperationId") != expected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if ((item.at("Phase") != "Pending" && item.at("Phase") != "Uncertain") || owners.size() != 1 || owner == owners.end())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Only the remaining owner can recover a failed overlay operation.");
        }
        else
        {
            if (item.at("Phase") != "Ready") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if (acquire)
            {
                if (owner == owners.end())
                {
                    if (owners.size() >= 4096) throw winrt::hresult_invalid_argument();
                    owners.push_back(consumer);
                }
            }
            else if (owner == owners.end()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            else if (owners.size() > 1) owners.erase(owner);
        }
    }
    std::vector<Parent> parents;
    std::vector<winrt::handle> parentPins;
    for (auto const& parent : item.at("Parents"))
    {
        auto parentId = parent.get<std::string>();
        RequireBaseOSLayerReadable(store, parentId);
        Json selected;
        for (auto const& entry : layers.Snapshot().at("Layers")) if (entry.at("Id") == parentId) selected = entry;
        if (selected.is_null() || selected.at("Phase") != "Ready" || selected.at("Kind") != "ReadOnly")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Overlay antecedents must be ready read-only layers.");
        parentPins.push_back(store.PinOwnedDirectory(store.ReadWitness(parentId)));
        parents.push_back({parentId, store.LayerPath(parentId).wstring()});
        CheckpointMaintenance::RequireDirectoryAllowed(parents.back().Path);
    }
    RequireBaseOSUnreferenced(store, item.at("DiskId").get<std::string>(), true);
    OverlayVolumePrivilege volumePrivilege;
    OverlayDisk disk(store, item.at("DirectoryWitness"), item.at("DiskIdentity").get<std::string>());
    if (create && disk.Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Existing mounted disks cannot be enrolled as owned overlay mounts.");
    // A new owner must observe the existing live mount. Releasing a nonfinal
    // owner only drops a reference. The final owner publishes intent before
    // observing native state, so an externally unloaded disk becomes recoverable
    // Uncertain rather than a permanently unreleasable Ready record.
    if (acquire)
        disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
    bool native = create || recover || (release && before.at("Owners").size() == 1);
    if (native && !create)
    {
        item["Phase"] = "Pending"; item["Operation"] = recover ? "Recover" : "Release";
        item["OperationId"] = HcsNamespaceIdentity::NewKernelId();
    }
    auto journalId = HcsNamespaceIdentity::NewKernelId();
    auto journalPath = store.RootPath() / (L"overlay." + std::wstring(winrt::to_hstring(journalId)) + L".json");
    Json journal{{"Version", 1}, {"JournalId", journalId}, {"Action", action}, {"ConsumerId", consumer},
        {"ExpectedRevision", revision}, {"Before", before}, {"Intent", item}, {"Steps", Json::array()}};
    if (recover) journal["ExpectedOperationId"] = input.at("ExpectedOperationId");
    store.WriteMetadata(journalPath, journal);
    if (create) overlays.Add(item, revision);
    else { overlays.Advance(revision); overlays.Find(id) = item; }
    overlays.Publish(store);
    auto persist = [&](std::string const& stage)
    {
        item["Stage"] = stage;
        overlays.Advance(Unsigned(overlays.Snapshot().at("Revision"))); overlays.Find(id) = item;
        overlays.Publish(store);
        journal["Steps"].push_back({{"Stage", stage}, {"Revision", overlays.Snapshot().at("Revision")}});
        store.WriteMetadata(journalPath, journal);
    };
    HRESULT result = S_OK;
    if (native) try
    {
        if (create)
        {
            persist("MountIntent"); disk.Attach();
            disk.ObserveVolume(api, {}, {});
            item["MountPath"] = winrt::to_string(disk.MountPath()); item["MountIdentity"] = disk.MountIdentity();
            persist("Mounted"); persist("AttachIntent");
            winrt::check_hresult(api.OverlayVolume(disk.MountPath(), parents, item.at("FilterType").get<std::string>(), true));
            item["Phase"] = "Ready"; item["LastHResult"] = 0; persist("Attached");
        }
        else
        {
            auto stage = item.at("Stage").get<std::string>();
            if (!disk.Loaded())
            {
                if (!recover) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
                // Recovery observes absence through the exact saved disk handle;
                // it never remounts a disk to make a cleanup operation succeed.
                journal["ObservedUnloaded"] = true;
            }
            else
            {
                if (stage == "Reserved") throw winrt::hresult_access_denied(L"No owned mount intent was published for this attachment.");
                if (!item.at("MountPath").get<std::string>().empty())
                    disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
                bool overlayMayExist = stage != "MountIntent" && stage != "Mounted" && stage != "OverlayDetached" && stage != "DiskDetachIntent";
                if (overlayMayExist)
                {
                    disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
                    persist("DetachIntent");
                    winrt::check_hresult(api.OverlayVolume(disk.MountPath(), parents, item.at("FilterType").get<std::string>(), false));
                    persist("OverlayDetached");
                }
                // Before a mount was observed, the durable MountIntent alone
                // owns this exact VHD attachment. No overlay call was possible;
                // keep that stage until observed disk absence is published.
                if (stage != "MountIntent") persist("DiskDetachIntent");
                disk.Detach();
            }
        }
    }
    catch (...)
    {
        result = Mile::WinRT::ToHResultError().code();
        item["Phase"] = "Uncertain"; item["LastHResult"] = static_cast<std::uint32_t>(result);
        journal["NativeOrPublicationHResult"] = static_cast<std::uint32_t>(result);
        // No fallback detach, recursive delete, retry or release of owners.
        persist(item.at("Stage").get<std::string>());
    }
    if (native && !create && SUCCEEDED(result))
    {
        // Final publication is outside the native-failure handler. If it fails,
        // the last published valid record retains its owner or is Released;
        // never rewrite an ownerless uncertain record after a publication error.
        item["Phase"] = "Released"; item["Owners"] = Json::array(); item["LastHResult"] = 0; persist("Detached");
    }
    journal["Final"] = item; journal["HResult"] = static_cast<std::uint32_t>(result);
    store.WriteMetadata(journalPath, journal);
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
        {"LeaseId", id}, {"OperationId", item.at("OperationId")}, {"JournalId", journalId}, {"NativeRequired", native},
        {"Overlays", overlays.Snapshot()}, {"Disks", disks.Snapshot()}, {"Catalog", layers.Snapshot()}};
}
} // namespace NanaBox::HcsLayers
