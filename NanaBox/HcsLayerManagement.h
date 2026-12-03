// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSManagement.h"
#include "HcsLayerOCIImport.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerApi.h"
#include "HcsLayerStore.h"
#include "HcsLayerDiskManagement.h"
#include "HcsLayerFilterManagement.h"
#include "HcsLayerOverlayManagement.h"
#include "HcsLayerLegacyManagement.h"

namespace NanaBox::HcsLayers
{
// Administrative entry point. Source/export folders are explicitly selected,
// protected local directories. Destructive paths always come from this store.
inline nlohmann::json Execute(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if(input.is_object()&&input.contains("Action")&&input.at("Action").is_string())
    {
        auto action=input.at("Action").get<std::string>();
        if(action=="HcsLayerImportOCI"||action=="HcsLayerReconcileOCIImport") return ExecuteOCIImport(input);
        if(action=="HcsLayerRecoverBaseOSMount") return RecoverBaseOSMount(input);
        if(action=="HcsLayerAcquireBaseOSMount"||action=="HcsLayerReleaseBaseOSMount")
            return ExecuteBaseOSMount(input);
        if(action=="HcsLayerBaseOSList"||action=="HcsLayerSetupBaseOSLayer"||action=="HcsLayerSetupBaseOSVolume"||
           action=="HcsLayerGetVhdMountPath"||action=="HcsLayerRecoverBaseOS")
            return ExecuteManagedBaseOS(input);
        if(action=="HcsLayerLegacyLeaseList"||action=="HcsLayerInitializeLegacyWritable"||action=="HcsLayerAcquireLegacyLease"||action=="HcsLayerExportLegacyWritable"||action=="HcsLayerReleaseLegacyLease"||action=="HcsLayerRecoverLegacyLease")
            return ExecuteLegacy(input);
        if(action=="HcsLayerOverlayList"||action=="HcsLayerCreateOverlayLease"||action=="HcsLayerAcquireOverlayLease"||action=="HcsLayerReleaseOverlayLease"||action=="HcsLayerRecoverOverlayLease")
            return ExecuteOverlay(input);
        if(action=="HcsLayerAttachStorageFilter"||action=="HcsLayerDetachStorageFilter"||action=="HcsLayerRecoverStorageFilter")
            return ExecuteFilter(input);
        if(action=="HcsLayerVirtualDiskList"||action=="HcsLayerCreateVirtualDisk"||action=="HcsLayerFormatVirtualDisk"||action=="HcsLayerDeleteVirtualDisk"||action=="HcsLayerDiscardVirtualDisk")
            return ExecuteDisk(input);
    }
    auto request = Parse(input);
    HostCpuGroups::RequireAdministrator();
    Api api;
    if (request.Operation == Action::Capabilities)
    {
        auto capabilities = api.Capabilities();
        capabilities["ImportOCIProductWorkflow"] = true;
        Json oci = {{"ProductEntryPoint", "HcsLayerImportOCI"},
            {"Pipeline", "Microsoft.hcsshim/ociwclayer@v0.13.0"}, {"RequiresPackagedHelper", true},
            {"ArchiveFormats", Json::array({"tar", "tar+gzip"})}, {"UtilityVMPostprocessing", true}, {"HostOperationVerified", false}};
        return {{"Version", 1}, {"Success", true}, {"Capabilities", capabilities}, {"OCIImport", oci}};
    }
    Store store;
    auto catalog = store.Read();
    if (request.Operation == Action::List)
        return {{"Version", 1}, {"Success", true}, {"Catalog", catalog.Snapshot()}};
    // Disk/legacy mounts require managed VHD enrollment and ownership leases;
    // these are never emulated with caller-provided native HANDLE values.
    bool create = request.Operation == Action::Import || request.Operation == Action::InitializeWritable;
    bool exportLayer = request.Operation == Action::Export;
    bool destroy = request.Operation == Action::Destroy;
    if (!create && !exportLayer && !destroy)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
            L"This operation requires the managed layer disk/filter workflow.");
    if (!create)
    {
        if (exportLayer) RequireBaseOSLayerReadable(store, request.Id);
        else RequireBaseOSUnreferenced(store, request.Id, false);
    }
    if (!create) OverlayCatalog::Read(store).RequireUnreferenced(request.Id, false);
    if (!create) LegacyCatalog::Read(store).RequireUnreferenced(request.Id, false);
    std::vector<winrt::handle> pins;
    std::vector<std::vector<winrt::handle>> ancestors;
    std::filesystem::path folder;
    if (request.Operation == Action::Import || exportLayer)
    {
        folder = CheckpointArtifacts::Canonical(request.Folder);
        store.ValidateExternalFolder(folder);
        ancestors.push_back(CheckpointArtifacts::PinAncestors(folder));
        pins.push_back(RuntimeStorage::RequireProtectedStorage(folder));
        CheckpointMaintenance::RequireDirectoryAllowed(folder.wstring());
        FILE_STANDARD_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(pins.back().get(), FileStandardInfo, &info, sizeof(info)));
        if (!info.Directory) throw winrt::hresult_invalid_argument();
        if (exportLayer && !std::filesystem::is_empty(folder))
            throw winrt::hresult_invalid_argument(L"Choose an empty protected export directory.");
        // Pin all source descendants before allowing native elevated import.
        // Imported reparse points/hard links are refused, not followed.
        if (!exportLayer)
        {
            std::size_t count = 0;
            for (auto const& entry : std::filesystem::recursive_directory_iterator(folder))
            {
                if (++count > 131072) throw winrt::hresult_invalid_argument(L"The layer source exceeds the supported entry limit.");
                pins.push_back(RuntimeStorage::RequireProtectedStorage(entry.path()));
            }
        }
    }
    auto selected = Json();
    if (!create)
    {
        for (auto const& layer : catalog.Snapshot().at("Layers"))
            if (layer.at("Id") == request.Id) selected = layer;
        if (selected.is_null()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        request.Parents = selected.at("Parents").get<std::vector<std::string>>();
    }
    std::vector<Parent> parents;
    for (auto const& id : request.Parents)
    {
        RequireBaseOSLayerReadable(store, id);
        auto witness = store.ReadWitness(id);
        pins.push_back(store.PinOwnedDirectory(witness));
        parents.push_back({id, store.LayerPath(id).wstring()});
        CheckpointMaintenance::RequireDirectoryAllowed(parents.back().Path);
    }
    std::string operation = create ? (request.Operation == Action::Import ? "Import" : "InitializeWritable")
                                   : destroy ? "Destroy" : "Export";
    std::string id = request.Id;
    std::string nonce;
    if (create)
    {
        id = catalog.Create(request.Operation == Action::Import ? "ReadOnly" : "Writable",
            request.Parents, operation, request.ExpectedRevision);
        for (auto const& layer : catalog.Snapshot().at("Layers"))
            if (layer.at("Id") == id) nonce = layer.at("OperationId").get<std::string>();
    }
    else nonce = catalog.Begin(id, operation, request.ExpectedRevision);
    auto path = store.LayerPath(id);
    CheckpointMaintenance::RequireDirectoryAllowed(path.wstring());
    // Reservation and parent references are durable before any disk mutation.
    store.Publish(catalog);
    HRESULT result = E_FAIL;
    bool deleted = false;
    try
    {
        auto witness = create ? store.CreateOwnedDirectory(id) : store.ReadWitness(id);
        auto layerPin = store.PinOwnedDirectory(witness);
        if (destroy)
        {
            // The native destroy API must remove this directory. Its trusted,
            // pinned administrative parent prevents an unprivileged swap.
            layerPin.close();
            result = api.Destroy(path.wstring());
            if (SUCCEEDED(result))
            {
                auto attributes = ::GetFileAttributesW(path.c_str());
                auto error = ::GetLastError();
                deleted = attributes == INVALID_FILE_ATTRIBUTES && error == ERROR_FILE_NOT_FOUND;
            }
        }
        else if (exportLayer)
            result = api.Export(path.wstring(), folder.wstring(), parents, selected.at("Kind") == "Writable");
        else if (request.Operation == Action::Import)
            result = api.ImportReadOnly(path.wstring(), folder.wstring(), parents);
        else result = api.Initialize(path.wstring(), parents);
    }
    catch (...) { result = Mile::WinRT::ToHResultError().code(); }
    catalog.Complete(id, nonce, result, deleted, Unsigned(catalog.Snapshot().at("Revision")));
    store.Publish(catalog);
    return {{"Version", 1}, {"Success", SUCCEEDED(result) && (!destroy || deleted)},
        {"HResult", static_cast<std::uint32_t>(result)}, {"LayerId", id},
        {"OperationId", nonce}, {"Catalog", catalog.Snapshot()}};
}
} // namespace NanaBox::HcsLayers
