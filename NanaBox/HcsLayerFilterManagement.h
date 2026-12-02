// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSGuard.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerApi.h"
#include "HcsLayerStore.h"

namespace NanaBox::HcsLayers
{
// Managed administrative leases, not runtime container attachment. ConsumerId
// is a stable UUID chosen by the administrative caller, never a native handle.
inline nlohmann::json ExecuteFilter(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 8192 || Unsigned(input.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool acquire = action == "HcsLayerAttachStorageFilter";
    bool recover = action == "HcsLayerRecoverStorageFilter";
    if (!acquire && !recover && action != "HcsLayerDetachStorageFilter") throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && key != "Id" && key != "ConsumerId" && key != "ExpectedRevision" &&
            !(recover && (key == "ExpectedOperationId" || key == "Confirmed")))
            throw winrt::hresult_invalid_argument();
    auto id = CanonicalNativeCheckpointId(input.at("Id").get<std::string>());
    auto owner = CanonicalNativeCheckpointId(input.at("ConsumerId").get<std::string>());
    auto revision = Unsigned(input.at("ExpectedRevision"));
    std::string expected;
    if (recover)
    {
        if (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>())
            throw winrt::hresult_invalid_argument(L"Confirm detaching the failed managed filter lease.");
        expected = CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>());
    }
    HostCpuGroups::RequireAdministrator();
    Api api;
    auto capabilities = api.Capabilities();
    if (!capabilities.at("AttachStorageFilter").get<bool>() || !capabilities.at("DetachStorageFilter").get<bool>())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"This host does not provide both managed storage-filter APIs.");
    Store store;
    RequireBaseOSUnreferenced(store, id, false);
    auto catalog = store.Read();
    Json before;
    for (auto const& layer : catalog.Snapshot().at("Layers")) if (layer.at("Id") == id) before = layer;
    if (before.is_null()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    auto intent = catalog.BeginFilter(id, owner, acquire, recover, expected, revision);
    // Verify every directory even for another owner's reference-only change.
    // Pins exclude replacement throughout the durable/native transaction.
    auto witness = store.ReadWitness(id);
    auto directory = store.PinOwnedDirectory(witness);
    auto layerPath = store.LayerPath(id).wstring();
    CheckpointMaintenance::RequireDirectoryAllowed(layerPath);
    std::vector<winrt::handle> pins;
    std::vector<Parent> parents;
    for (auto const& parent : before.at("Parents"))
    {
        auto parentId = parent.get<std::string>();
        auto parentWitness = store.ReadWitness(parentId);
        pins.push_back(store.PinOwnedDirectory(parentWitness));
        parents.push_back({parentId, store.LayerPath(parentId).wstring()});
        CheckpointMaintenance::RequireDirectoryAllowed(parents.back().Path);
    }
    // Each request retains its own journal; recovering never overwrites the
    // failed operation's nonce/HRESULT/owner/identity evidence.
    auto journalId = HcsNamespaceIdentity::NewKernelId();
    auto journalPath = store.RootPath() / (L"filter." + std::wstring(winrt::to_hstring(journalId)) + L".json");
    Json journal{{"Version", 1}, {"JournalId", journalId}, {"Action", action}, {"LayerId", id},
        {"ConsumerId", owner}, {"ExpectedRevision", revision}, {"ExpectedOperationId", expected},
        {"OperationId", intent.OperationId}, {"NativeRequired", intent.Native}, {"DirectoryWitness", witness},
        {"Before", before}, {"Status", "Intent"}};
    store.WriteMetadata(journalPath, journal);
    store.Publish(catalog);
    HRESULT result = S_OK;
    if (intent.Native)
    {
        try { result = api.StorageFilter(layerPath, parents, acquire); }
        catch (...) { result = Mile::WinRT::ToHResultError().code(); }
        journal["Status"] = "NativeReturned";
        journal["HResult"] = static_cast<std::uint32_t>(result);
        store.WriteMetadata(journalPath, journal);
        catalog.CompleteFilter(id, intent.OperationId, result, Unsigned(catalog.Snapshot().at("Revision")));
        store.Publish(catalog);
    }
    journal["Status"] = "CatalogPublished";
    journal["HResult"] = static_cast<std::uint32_t>(result);
    journal["FinalRevision"] = catalog.Snapshot().at("Revision");
    store.WriteMetadata(journalPath, journal);
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
        {"LayerId", id}, {"ConsumerId", owner}, {"OperationId", intent.OperationId}, {"JournalId", journalId},
        {"NativeCalled", intent.Native}, {"StorageRoot", winrt::to_string(store.RootPath().wstring())}, {"Catalog", catalog.Snapshot()}};
}
} // namespace NanaBox::HcsLayers
