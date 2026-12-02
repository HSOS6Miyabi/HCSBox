// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSGuard.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerApi.h"
#include "HcsLayerVirtualDisk.h"
#include "HcsLayerOverlayCatalog.h"
#include "HcsLayerLegacyCatalog.h"
#include <memory>

namespace NanaBox::HcsLayers
{
// Separate registry: a scratch VHD is not an initialized container layer and
// must not appear as an eligible antecedent in the layer selector.
inline nlohmann::json ExecuteDisk(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 8192 || Unsigned(input.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool list = action == "HcsLayerVirtualDiskList", create = action == "HcsLayerCreateVirtualDisk",
        format = action == "HcsLayerFormatVirtualDisk",discard=action=="HcsLayerDiscardVirtualDisk",
        remove=action=="HcsLayerDeleteVirtualDisk"||discard;
    if (!list && !create && !format && !remove) throw winrt::hresult_invalid_argument();
    for (auto const& [key, value] : input.items())
        if (key != "Version" && key != "Action" && !(key == "ExpectedRevision" && !list) &&
            !(key=="ExpectedOperationId"&&discard) && !(key == "CapacityBytes" && create) && !(key == "Id" && (format||remove)) && !(key == "Confirmed" && (format||remove)))
            throw winrt::hresult_invalid_argument();
    HostCpuGroups::RequireAdministrator();
    std::unique_ptr<Api> api;
    if(format)
    {
        api=std::make_unique<Api>();
        if(!api->Capabilities().at("FormatWritableVhd").get<bool>())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This host does not provide HcsFormatWritableLayerVhd.");
    }
    Store store;
    auto root = store.RootPath();
    auto path = root / L"disks.json";
    Catalog catalog;
    auto attributes = ::GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        auto error = ::GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    else catalog = Catalog(Json::parse(RuntimeStorage::ReadProtectedText(path, 4 * 1024 * 1024)));
    if (list) return {{"Version", 1}, {"Success", true}, {"StorageRoot",winrt::to_string(root.wstring())}, {"Disks", catalog.Snapshot()}};
    auto revision = Unsigned(input.at("ExpectedRevision"));
    auto capacity = create ? Unsigned(input.at("CapacityBytes")) : 0;
    if (create && (capacity < 64ULL * 1024 * 1024 || capacity > 16ULL * 1024 * 1024 * 1024 * 1024 || capacity % (1024 * 1024)))
        throw winrt::hresult_invalid_argument();
    if ((format||remove) && (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>()))
        throw winrt::hresult_invalid_argument(L"Confirm this destructive operation on the managed scratch disk.");
    auto id = create ? catalog.Create("Writable", {}, "CreateVirtualDisk", revision)
                     : CanonicalNativeCheckpointId(input.at("Id").get<std::string>());
    if (!create) RequireBaseOSUnreferenced(store, id, true);
    if (!create) OverlayCatalog::Read(store).RequireUnreferenced(id, true);
    if (!create) LegacyCatalog::Read(store).RequireUnreferenced(id, true);
    std::string nonce;
    if (create)
    {
        CheckpointMaintenance::RequireDirectoryAllowed(store.LayerPath(id).wstring());
        for (auto const& disk : catalog.Snapshot().at("Layers"))
            if (disk.at("Id") == id) nonce = disk.at("OperationId").get<std::string>();
    }
    else nonce = discard?catalog.BeginDiscard(id,input.at("ExpectedOperationId").get<std::string>(),revision):catalog.Begin(id, remove?"Destroy":"FormatWritableVhd", revision);
    auto identityPath=root/(std::wstring(winrt::to_hstring(id))+L".disk.json");
    Json metadata;std::unique_ptr<VirtualDisk> disk;
    if(!create)
    {
        auto directory=store.ReadWitness(id);
        metadata=Json::parse(RuntimeStorage::ReadProtectedText(identityPath,4096));
        if(metadata.size()!=5||metadata.at("Version")!=1||metadata.at("Id")!=id||!metadata.at("Formatted").is_boolean())
            throw winrt::hresult_access_denied();
        capacity=Unsigned(metadata.at("CapacityBytes"));
        disk=std::make_unique<VirtualDisk>(store,directory,false,capacity,metadata.at("FileIdentity").get<std::string>(),discard);
        if(remove)disk->PrepareRemoval();
    }
    // Busy/identity/preflight failures above leave the persisted catalog Ready.
    // Once the destructive operation starts, failure is conservatively uncertain.
    store.WriteMetadata(path, catalog.Snapshot());
    HRESULT result = E_FAIL;
    try
    {
        if (create)
        {
            auto directory=store.CreateOwnedDirectory(id);
            disk=std::make_unique<VirtualDisk>(store,directory,true,capacity);
            metadata = {{"Version", 1}, {"Id", id}, {"CapacityBytes", capacity},
                {"FileIdentity", disk->Identity()}, {"Formatted", false}};
            store.WriteMetadata(identityPath, metadata);
            result = S_OK;
        }
        else if(remove){disk->Remove();result=S_OK;}
        else
        {
            result = api->Format(disk->Handle());
            if (SUCCEEDED(result)) { metadata["Formatted"] = true; store.WriteMetadata(identityPath, metadata); }
        }
    }
    catch (...) { result = Mile::WinRT::ToHResultError().code(); }
    catalog.Complete(id, nonce, result, remove&&SUCCEEDED(result), Unsigned(catalog.Snapshot().at("Revision")));
    store.WriteMetadata(path, catalog.Snapshot());
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
        {"DiskId", id}, {"StorageRoot",winrt::to_string(root.wstring())}, {"Disks", catalog.Snapshot()}};
}
} // namespace NanaBox::HcsLayers
