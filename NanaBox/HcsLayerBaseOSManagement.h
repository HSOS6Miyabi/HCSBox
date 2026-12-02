// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSCommand.h"
#include <string_view>
#include "HcsLayerBaseOSGuard.h"
#include "HcsLayerVirtualDisk.h"
#include "HcsLayerOverlayDisk.h"
#include "HcsLayerOverlayCatalog.h"

namespace NanaBox::HcsLayers
{
inline Catalog ReadBaseOSDisks(Store& store)
{
    return Catalog(ReadBaseOSMetadata(store, L"disks.json", Catalog().Snapshot()));
}
inline nlohmann::json BaseOSDiskMetadata(Store& store, std::string const& diskId, Catalog const& disks)
{
    nlohmann::json selected;
    for (auto const& row : disks.Snapshot().at("Layers")) if (row.at("Id") == diskId) selected = row;
    if (selected.is_null() || selected.at("Phase") != "Ready" || selected.at("Kind") != "Writable" ||
        !selected.at("References").empty() || !selected.at("Parents").empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Select an unreferenced ready managed VHD.");
    auto metadata = nlohmann::json::parse(RuntimeStorage::ReadProtectedText(store.RootPath() /
        (std::wstring(winrt::to_hstring(diskId)) + L".disk.json"), 4096));
    if (!metadata.is_object() || metadata.size() != 5 || metadata.at("Version") != 1 || metadata.at("Id") != diskId ||
        !metadata.at("Formatted").is_boolean() || !metadata.at("Formatted").get<bool>())
        throw winrt::hresult_invalid_argument(L"Format the managed scratch VHD before base OS setup.");
    LegacyCatalog::Identity(metadata.at("FileIdentity"));
    auto capacity = Unsigned(metadata.at("CapacityBytes"));
    if (capacity < 64ULL * 1024 * 1024 || capacity > 16ULL * 1024 * 1024 * 1024 * 1024 || capacity % (1024 * 1024))
        throw winrt::hresult_invalid_argument();
    return metadata;
}
class StoreBaseOSAdmission final : public BaseOS::Admission
{
    Store& Storage;
    Api& Native;
    BaseOS::Evidence Evidence;
    winrt::handle LayerPin, DiskDirectoryPin, FilePin;
    std::unique_ptr<VirtualDisk> UnmountedDisk;
    std::unique_ptr<OverlayDisk> MountedDisk;
    nlohmann::json LayerWitness, DiskWitness, Mount;
public:
    StoreBaseOSAdmission(Store& store, Api& api, BaseOS::Request const& request, bool recovery)
        : Storage(store), Native(api)
    {
        HostCpuGroups::RequireAdministrator(); // Authenticated caller must be administrator.
        auto layers = store.Read(); auto disks = ReadBaseOSDisks(store);
        if (Unsigned(layers.Snapshot().at("Revision")) != request.ExpectedLayerRevision ||
            Unsigned(disks.Snapshot().at("Revision")) != request.ExpectedDiskRevision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        // Catalog::Begin checks readiness, children and filter references. The
        // private copy is a preflight, not another durable mutable operation.
        nlohmann::json selectedLayer;
        for (auto const& row : layers.Snapshot().at("Layers")) if (row.at("Id") == request.LayerId) selectedLayer = row;
        if (selectedLayer.is_null() || selectedLayer.at("Kind") != "ReadOnly" || !selectedLayer.at("Parents").empty())
            throw winrt::hresult_invalid_argument(L"Choose an imported root base OS layer.");
        auto probe = layers;
        (void)probe.Begin(request.LayerId, "SetupBaseOS", request.ExpectedLayerRevision);
        OverlayCatalog::Read(store).RequireUnreferenced(request.LayerId, false);
        LegacyCatalog::Read(store).RequireUnreferenced(request.LayerId, false);
        OverlayCatalog::Read(store).RequireUnreferenced(request.DiskId, true);
        LegacyCatalog::Read(store).RequireUnreferenced(request.DiskId, true);
        if (!recovery)
        {
            ReadBaseOSCatalog(store).RequireUnreferenced(request.LayerId, false);
            ReadBaseOSCatalog(store).RequireUnreferenced(request.DiskId, true);
        }
        auto metadata = BaseOSDiskMetadata(store, request.DiskId, disks);
        LayerWitness = store.ReadWitness(request.LayerId); DiskWitness = store.ReadWitness(request.DiskId);
        LegacyCatalog::Witness(LayerWitness, request.LayerId); LegacyCatalog::Witness(DiskWitness, request.DiskId);
        LayerPin = store.PinOwnedDirectory(LayerWitness); DiskDirectoryPin = store.PinOwnedDirectory(DiskWitness);
        auto layerPath = store.LayerPath(request.LayerId);
        CheckpointMaintenance::RequireDirectoryAllowed(layerPath.wstring());
        auto diskPath = store.LayerPath(request.DiskId) / L"scratch.vhdx";
        CheckpointMaintenance::RequireDiskAllowed(diskPath.wstring());
        FilePin = RuntimeStorage::RequireProtectedStorage(diskPath);
        if (CheckpointArtifacts::Inspect(FilePin.get()).Identity != metadata.at("FileIdentity").get<std::string>()) throw winrt::hresult_access_denied();
        Evidence = {request.LayerId, request.DiskId, request.OwnerId,
            LayerWitness.at("DirectoryIdentity").get<std::string>(), DiskWitness.at("DirectoryIdentity").get<std::string>(),
            metadata.at("FileIdentity").get<std::string>(), request.ExpectedLayerRevision, request.ExpectedDiskRevision,
            request.Action == BaseOS::Operation::SetupLayer, request.MountLeaseId, {}, request.ExpectedMountRevision};
        if (Evidence.Unmounted)
        {
            BaseOSMountCatalog::Read(store).RequireUnreferenced(request.DiskId);
            UnmountedDisk = std::make_unique<VirtualDisk>(store, DiskWitness, false,
                Unsigned(metadata.at("CapacityBytes")), Evidence.DiskFileIdentity);
        }
        else
        {
            Mount = BaseOSMountCatalog::Read(store).Find(request.MountLeaseId);
            if (Mount.at("Phase") != "Ready" || Mount.at("OwnerId") != request.OwnerId ||
                Mount.at("DiskId") != request.DiskId || Mount.at("DirectoryWitness") != DiskWitness ||
                Mount.at("DiskIdentity") != Evidence.DiskFileIdentity ||
                Unsigned(Mount.at("Revision")) != request.ExpectedMountRevision ||
                Unsigned(Mount.at("DiskRevision")) != request.ExpectedDiskRevision)
                throw winrt::hresult_access_denied();
            Evidence.MountIdentity = Mount.at("MountIdentity").get<std::string>();
            MountedDisk = std::make_unique<OverlayDisk>(store, DiskWitness, Evidence.DiskFileIdentity);
            MountedDisk->ObserveVolume(api, Mount.at("MountPath").get<std::string>(), Evidence.MountIdentity);
            RequireBaseOSVolumeExclusive(store, Evidence.MountIdentity, Evidence.MountLeaseId);
        }
        BaseOS::CheckEvidence(request, Evidence);
    }
    BaseOS::Evidence const& Proof() const override { return Evidence; }
    void Revalidate() override
    {
        HostCpuGroups::RequireAdministrator();
        auto layer = Storage.PinOwnedDirectory(LayerWitness), disk = Storage.PinOwnedDirectory(DiskWitness);
        if (Storage.ReadWitness(Evidence.LayerId) != LayerWitness || Storage.ReadWitness(Evidence.DiskId) != DiskWitness ||
            CheckpointArtifacts::Inspect(FilePin.get()).Identity != Evidence.DiskFileIdentity)
            throw winrt::hresult_access_denied();
        CheckpointMaintenance::RequireDirectoryAllowed(Storage.LayerPath(Evidence.LayerId).wstring());
        CheckpointMaintenance::RequireDiskAllowed((Storage.LayerPath(Evidence.DiskId) / L"scratch.vhdx").wstring());
        if (MountedDisk)
        {
            if (BaseOSMountCatalog::Read(Storage).Find(Evidence.MountLeaseId) != Mount) throw winrt::hresult_access_denied();
            MountedDisk->ObserveVolume(Native, Mount.at("MountPath").get<std::string>(), Evidence.MountIdentity);
            RequireBaseOSVolumeExclusive(Storage, Evidence.MountIdentity, Evidence.MountLeaseId);
        }
        else
        {
            GET_VIRTUAL_DISK_INFO info{}; info.Version = GET_VIRTUAL_DISK_INFO_IS_LOADED; ULONG size = sizeof(info);
            winrt::check_win32(::GetVirtualDiskInformation(UnmountedDisk->Handle(), &size, &info, nullptr));
            if (info.IsLoaded) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        }
    }
    BaseOS::NativeResult Invoke(BaseOS::Operation action, BaseOS::Options const& settings) override
    {
        OsLayerOptions options{settings.VirtualMachine, settings.DisableCiCacheOptimization, settings.SkipUpdateBcdForBoot};
        auto path = Storage.LayerPath(Evidence.LayerId).wstring();
        if (action == BaseOS::Operation::SetupLayer && UnmountedDisk)
            return {static_cast<std::uint32_t>(Native.Setup(path, UnmountedDisk->Handle(), options, false)), {}};
        if (!MountedDisk) throw winrt::hresult_access_denied();
        MountedDisk->ObserveVolume(Native, Mount.at("MountPath").get<std::string>(), Evidence.MountIdentity);
        if (action == BaseOS::Operation::GetMountPath) return {0, MountedDisk->MountPath()};
        if (action != BaseOS::Operation::SetupVolume) throw winrt::hresult_invalid_argument();
        return {static_cast<std::uint32_t>(Native.SetupOwnedVolume(path, MountedDisk->MountPath(), options)), {}};
    }
};
inline bool BaseOSSchema25Supported()
{
    struct Module { HMODULE Value = nullptr; ~Module() { if (Value) ::FreeLibrary(Value); } } module;
    module.Value = ::LoadLibraryExW(L"computecore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module.Value) winrt::throw_last_error();
    using Query = HRESULT (WINAPI*)(PCWSTR, PWSTR*);
    auto query = reinterpret_cast<Query>(::GetProcAddress(module.Value, "HcsGetServiceProperties"));
    if (!query) return false;
    struct Document { PWSTR Value = nullptr; ~Document() { ::LocalFree(Value); } } document;
    winrt::check_hresult(query(L"{\"PropertyTypes\":[\"Basic\"]}", &document.Value));
    if (!document.Value) throw winrt::hresult_error(E_UNEXPECTED);
    auto size = ::wcsnlen_s(document.Value, 1048577);
    if (size > 1048576) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
    auto result = nlohmann::json::parse(winrt::to_string(std::wstring_view(document.Value, size)));
    auto const& properties = result.at("Properties");
    if (!properties.is_array() || properties.size() != 1) throw winrt::hresult_error(E_UNEXPECTED);
    auto const& versions = properties.at(0).at("SupportedSchemaVersions");
    if (!versions.is_array() || versions.size() > 256) throw winrt::hresult_error(E_UNEXPECTED);
    for (auto const& version : versions)
        if (Unsigned(version.at("Major")) == 2 && Unsigned(version.at("Minor")) >= 5) return true;
    return false;
}
class StoreBaseOSEffects final : public BaseOS::Effects
{
    Store& Storage;
    Api Native;
public:
    explicit StoreBaseOSEffects(Store& store) : Storage(store) {}
    bool Supports(BaseOS::Operation action, BaseOS::Options const& options) override
    {
        if (options.SkipUpdateBcdForBoot && !BaseOSSchema25Supported()) return false;
        auto caps = Native.Capabilities();
        if (action == BaseOS::Operation::SetupLayer) return caps.at("SetupBaseOSLayer").get<bool>();
        return caps.at("GetVhdMountPath").get<bool>() &&
            (action == BaseOS::Operation::GetMountPath || caps.at("SetupBaseOSVolume").get<bool>());
    }
    std::unique_ptr<BaseOS::Admission> Admit(BaseOS::Request const& request) override
    {
        return std::make_unique<StoreBaseOSAdmission>(Storage, Native, request, false);
    }
    std::unique_ptr<BaseOS::Admission> Readmit(BaseOS::Record const& record, BaseOS::RecoveryRequest const& recovery) override
    {
        HostCpuGroups::RequireAdministrator();
        if (!recovery.Confirmed || recovery.OwnerId != record.Resources.OwnerId || recovery.OperationId != record.OperationId ||
            ReadBaseOSCatalog(Storage).Find(record.OperationId).Revision != recovery.ExpectedRevision)
            throw winrt::hresult_access_denied();
        auto const& proof = record.Resources;
        BaseOS::Request request; request.Action = record.Action; request.LayerId = proof.LayerId; request.DiskId = proof.DiskId;
        request.OwnerId = proof.OwnerId; request.ExpectedLayerRevision = proof.LayerRevision; request.ExpectedDiskRevision = proof.DiskRevision;
        request.MountLeaseId = proof.MountLeaseId; request.ExpectedMountRevision = proof.MountRevision; request.Settings = record.Settings;
        return std::make_unique<StoreBaseOSAdmission>(Storage, Native, request, true);
    }
    std::string NewOperationId() override { return HcsNamespaceIdentity::NewKernelId(); }
    void Publish(BaseOS::Record const& record, std::uint64_t previousRevision, bool initial) override
    {
        auto catalog = ReadBaseOSCatalog(Storage);
        catalog.PublishRecord(record, Unsigned(catalog.Snapshot().at("Revision")), previousRevision, initial);
        Storage.WriteMetadata(Storage.RootPath() / L"baseos.json", catalog.Snapshot());
        if (ReadBaseOSCatalog(Storage).Snapshot() != catalog.Snapshot())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    BaseOS::Record Read(std::string const& operationId) override { return ReadBaseOSCatalog(Storage).Find(operationId); }
};
inline nlohmann::json ExecuteBaseOSMount(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 8192 || Unsigned(input.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool acquire = action == "HcsLayerAcquireBaseOSMount";
    if (!acquire && action != "HcsLayerReleaseBaseOSMount") throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && key != "OwnerId" && key != "ExpectedRevision" && key != "Confirmed" &&
            !(acquire && (key == "DiskId" || key == "ExpectedDiskRevision")) &&
            !(!acquire && (key == "Id" || key == "ExpectedOperationId" || key == "ExpectedMountRevision")))
            throw winrt::hresult_invalid_argument();
    if (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>())
        throw winrt::hresult_invalid_argument(L"Confirm changing the selected owned Base OS mount.");
    HostCpuGroups::RequireAdministrator();
    auto owner = CanonicalNativeCheckpointId(input.at("OwnerId").get<std::string>());
    Store store; auto mounts = BaseOSMountCatalog::Read(store);
    auto revision = Unsigned(input.at("ExpectedRevision"));
    if (revision != Unsigned(mounts.Snapshot().at("Revision")))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Api api;
    if (!api.Capabilities().at("GetVhdMountPath").get<bool>())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    Json item;
    if (acquire)
    {
        auto diskId = CanonicalNativeCheckpointId(input.at("DiskId").get<std::string>());
        auto disks = ReadBaseOSDisks(store);
        auto diskRevision = Unsigned(input.at("ExpectedDiskRevision"));
        if (diskRevision != Unsigned(disks.Snapshot().at("Revision")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        RequireBaseOSUnreferenced(store, diskId, true);
        OverlayCatalog::Read(store).RequireUnreferenced(diskId, true);
        LegacyCatalog::Read(store).RequireUnreferenced(diskId, true);
        auto metadata = BaseOSDiskMetadata(store, diskId, disks);
        item = {{"Id", HcsNamespaceIdentity::NewKernelId()}, {"DiskId", diskId}, {"OwnerId", owner},
            {"OperationId", HcsNamespaceIdentity::NewKernelId()}, {"Phase", "AttachIntent"},
            {"DiskIdentity", metadata.at("FileIdentity")}, {"DirectoryWitness", store.ReadWitness(diskId)},
            {"DiskRevision", diskRevision}, {"Revision", 1}, {"LastHResult", 0}, {"MountPath", ""}, {"MountIdentity", ""}};
    }
    else
    {
        auto id = CanonicalNativeCheckpointId(input.at("Id").get<std::string>());
        item = mounts.Find(id);
        if (item.at("Phase") != "Ready" || item.at("OwnerId") != owner ||
            item.at("OperationId") != CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>()) ||
            Unsigned(item.at("Revision")) != Unsigned(input.at("ExpectedMountRevision")))
            throw winrt::hresult_access_denied();
        ReadBaseOSCatalog(store).RequireMountUnreferenced(id);
        OverlayCatalog::Read(store).RequireUnreferenced(item.at("DiskId").get<std::string>(), true);
        LegacyCatalog::Read(store).RequireUnreferenced(item.at("DiskId").get<std::string>(), true);
    }
    OverlayVolumePrivilege privilege;
    OverlayDisk disk(store, item.at("DirectoryWitness"), item.at("DiskIdentity").get<std::string>());
    if (acquire)
    {
        if (disk.Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"An existing host mount cannot be enrolled.");
    }
    else disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
    auto persist = [&](char const* phase, std::uint32_t result)
    {
        auto current = Unsigned(item.at("Revision"));
        if (current == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        item["Revision"] = current + 1; item["Phase"] = phase; item["LastHResult"] = result;
        mounts.Put(item, Unsigned(mounts.Snapshot().at("Revision")), false); mounts.Publish(store);
    };
    // No mutation before a durable ownership intent and exact readback.
    if (acquire) { mounts.Put(item, revision, true); mounts.Publish(store); }
    else
    {
        item["OperationId"] = HcsNamespaceIdentity::NewKernelId();
        persist("DetachIntent", 0);
    }
    HRESULT result = E_FAIL;
    try
    {
        if (acquire)
        {
            disk.Attach(); disk.ObserveVolume(api, {}, {});
            RequireBaseOSVolumeExclusive(store, disk.MountIdentity(), item.at("Id").get<std::string>());
            item["MountPath"] = winrt::to_string(disk.MountPath()); item["MountIdentity"] = disk.MountIdentity();
        }
        else
        {
            disk.ObserveVolume(api, item.at("MountPath").get<std::string>(), item.at("MountIdentity").get<std::string>());
            disk.Detach();
        }
        result = S_OK;
    }
    catch (...) { result = Mile::WinRT::ToHResultError().code(); }
    persist(FAILED(result) ? "Uncertain" : acquire ? "Ready" : "Released", static_cast<std::uint32_t>(result));
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
        {"Lease", item}, {"Mounts", mounts.Snapshot()}, {"ResourcesRetained", acquire || FAILED(result)}};
}
inline nlohmann::json RecoverBaseOSMount(nlohmann::json const& input)
{
    if (!input.is_object() || input.size() != 8 || input.dump().size() > 8192 ||
        Unsigned(input.at("Version")) != 1 || input.at("Action") != "HcsLayerRecoverBaseOSMount" ||
        !input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>()) throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && key != "Id" && key != "OwnerId" && key != "ExpectedRevision" &&
            key != "ExpectedMountRevision" && key != "ExpectedOperationId" && key != "Confirmed")
            throw winrt::hresult_invalid_argument();
    HostCpuGroups::RequireAdministrator(); Store store;
    auto mounts = BaseOSMountCatalog::Read(store);
    auto item = mounts.Find(CanonicalNativeCheckpointId(input.at("Id").get<std::string>()));
    if (Unsigned(input.at("ExpectedRevision")) != Unsigned(mounts.Snapshot().at("Revision")) ||
        Unsigned(input.at("ExpectedMountRevision")) != Unsigned(item.at("Revision")) ||
        item.at("OwnerId") != CanonicalNativeCheckpointId(input.at("OwnerId").get<std::string>()) ||
        item.at("OperationId") != CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>()))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto pin = store.PinOwnedDirectory(item.at("DirectoryWitness"));
    auto diskPath = store.LayerPath(item.at("DiskId").get<std::string>()) / L"scratch.vhdx";
    auto file = RuntimeStorage::RequireProtectedStorage(diskPath);
    if (CheckpointArtifacts::Inspect(file.get()).Identity != item.at("DiskIdentity").get<std::string>())
        throw winrt::hresult_access_denied();
    auto phase = item.at("Phase").get<std::string>();
    if (phase != "Uncertain")
    {
        if (phase != "AttachIntent" && phase != "DetachIntent") throw winrt::hresult_illegal_method_call();
        auto revision = Unsigned(item.at("Revision"));
        if (revision == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        item["Revision"] = revision + 1; item["Phase"] = "Uncertain"; item["LastHResult"] = static_cast<std::uint32_t>(E_FAIL);
        mounts.Put(item, Unsigned(mounts.Snapshot().at("Revision")), false); mounts.Publish(store);
    }
    // No replay, adoption of an unknown mounted volume, detach, or deletion.
    return {{"Version", 1}, {"Success", false}, {"HResult", item.at("LastHResult")},
        {"ResourcesRetained", true}, {"Lease", item}, {"Mounts", mounts.Snapshot()}};
}
inline nlohmann::json ExecuteManagedBaseOS(nlohmann::json const& input)
{
    HostCpuGroups::RequireAdministrator();
    Store store;
    auto action = input.at("Action").get<std::string>();
    if (action == "HcsLayerBaseOSList")
    {
        if (!input.is_object() || input.size() != 2 || Unsigned(input.at("Version")) != 1) throw winrt::hresult_invalid_argument();
        return {{"Version", 1}, {"Success", true}, {"BaseOS", ReadBaseOSCatalog(store).Snapshot()},
            {"Mounts", BaseOSMountCatalog::Read(store).Snapshot()}, {"Catalog", store.Read().Snapshot()},
            {"Disks", ReadBaseOSDisks(store).Snapshot()}};
    }
    OverlayVolumePrivilege privilege;
    StoreBaseOSEffects effects(store);
    if (action == "HcsLayerRecoverBaseOS") return RecoverBaseOS(input, effects);
    return ExecuteBaseOS(input, effects);
}
} // namespace NanaBox::HcsLayers
