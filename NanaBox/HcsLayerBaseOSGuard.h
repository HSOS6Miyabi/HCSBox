// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSCatalog.h"
#include "HcsLayerOverlayCatalog.h"

namespace NanaBox::HcsLayers
{
inline nlohmann::json ReadBaseOSMetadata(Store& store, wchar_t const* name, nlohmann::json fallback)
{
    auto path = store.RootPath() / name;
    if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        auto error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) return fallback;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    return nlohmann::json::parse(RuntimeStorage::ReadProtectedText(path, 4 * 1024 * 1024));
}
inline BaseOSCatalog ReadBaseOSCatalog(Store& store)
{
    return BaseOSCatalog(ReadBaseOSMetadata(store, L"baseos.json", BaseOSCatalog().Snapshot()));
}
class BaseOSMountCatalog
{
    using Json = nlohmann::json;
    Json Value;
public:
    explicit BaseOSMountCatalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Mounts", Json::array()}})
        : Value(std::move(value)) { Validate(Value); }
    static void Validate(Json const& value)
    {
        if (!value.is_object() || value.size() != 3 || Unsigned(value.at("Version")) != 1 ||
            !value.at("Mounts").is_array() || value.at("Mounts").size() > 4096) throw winrt::hresult_invalid_argument();
        (void)Unsigned(value.at("Revision"));
        std::set<std::string> ids, disks, volumes;
        for (auto const& row : value.at("Mounts"))
        {
            if (!row.is_object() || row.size() != 12) throw winrt::hresult_invalid_argument();
            for (auto key : {"Id", "DiskId", "OwnerId", "OperationId"})
            {
                auto text = row.at(key).get<std::string>();
                if (CanonicalNativeCheckpointId(text) != text) throw winrt::hresult_invalid_argument();
            }
            if (!ids.emplace(row.at("Id").get<std::string>()).second) throw winrt::hresult_invalid_argument();
            auto phase = row.at("Phase").get<std::string>();
            if (phase != "AttachIntent" && phase != "Ready" && phase != "DetachIntent" && phase != "Released" && phase != "Uncertain")
                throw winrt::hresult_invalid_argument();
            if (phase != "Released" && !disks.emplace(row.at("DiskId").get<std::string>()).second)
                throw winrt::hresult_invalid_argument();
            LegacyCatalog::Identity(row.at("DiskIdentity"));
            LegacyCatalog::Witness(row.at("DirectoryWitness"), row.at("DiskId"));
            (void)Unsigned(row.at("DiskRevision"));
            auto rowRevision = Unsigned(row.at("Revision"));
            if ((phase == "AttachIntent" && rowRevision != 1) || (phase == "Ready" && rowRevision != 2) ||
                (phase == "DetachIntent" && rowRevision != 3) || (phase == "Released" && rowRevision != 4) ||
                (phase == "Uncertain" && rowRevision != 2 && rowRevision != 4)) throw winrt::hresult_invalid_argument();
            auto result = Unsigned(row.at("LastHResult"));
            if (result > UINT32_MAX || (phase == "Uncertain" ? !(result & 0x80000000ULL) : result != 0))
                throw winrt::hresult_invalid_argument();
            auto mount = row.at("MountPath").get<std::string>(), identity = row.at("MountIdentity").get<std::string>();
            if (mount.empty() != identity.empty()) throw winrt::hresult_invalid_argument();
            if (!mount.empty())
            {
                if (mount.size() != 49 || mount.compare(0, 11, "\\\\?\\Volume{") || mount[47] != '}' || mount[48] != '\\' ||
                    CanonicalNativeCheckpointId(mount.substr(11, 36)) != mount.substr(11, 36)) throw winrt::hresult_invalid_argument();
                LegacyCatalog::Identity(row.at("MountIdentity"));
                if (phase != "Released" && !volumes.emplace(identity).second) throw winrt::hresult_invalid_argument();
            }
            if ((phase == "Ready" || phase == "DetachIntent" || phase == "Released") && mount.empty())
                throw winrt::hresult_invalid_argument();
            if (phase == "AttachIntent" && !mount.empty()) throw winrt::hresult_invalid_argument();
        }
    }
    Json const& Snapshot() const { return Value; }
    Json Find(std::string const& id) const
    {
        for (auto const& row : Value.at("Mounts")) if (row.at("Id") == id) return row;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void RequireUnreferenced(std::string const& disk) const
    {
        for (auto const& row : Value.at("Mounts"))
            if (row.at("DiskId") == disk && row.at("Phase") != "Released")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A managed Base OS mount retains this disk.");
    }
    void Put(Json row, std::uint64_t expected, bool initial)
    {
        auto revision = Unsigned(Value.at("Revision"));
        if (revision != expected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (revision == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        auto next = Value; bool found = false;
        for (auto& prior : next["Mounts"]) if (prior.at("Id") == row.at("Id"))
        {
            if (initial || Unsigned(prior.at("Revision")) == UINT64_MAX ||
                Unsigned(row.at("Revision")) != Unsigned(prior.at("Revision")) + 1)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            for (auto key : {"DiskId", "OwnerId", "DiskIdentity", "DirectoryWitness", "DiskRevision"})
                if (prior.at(key) != row.at(key)) throw winrt::hresult_access_denied();
            auto before = prior.at("Phase").get<std::string>(), after = row.at("Phase").get<std::string>();
            if (!((before == "AttachIntent" && (after == "Ready" || after == "Uncertain")) ||
                  (before == "Ready" && after == "DetachIntent") ||
                  (before == "DetachIntent" && (after == "Released" || after == "Uncertain"))))
                throw winrt::hresult_illegal_method_call();
            if ((before == "Ready" ? prior.at("OperationId") == row.at("OperationId") :
                 prior.at("OperationId") != row.at("OperationId"))) throw winrt::hresult_access_denied();
            if (!prior.at("MountIdentity").get<std::string>().empty() &&
                (prior.at("MountIdentity") != row.at("MountIdentity") || prior.at("MountPath") != row.at("MountPath")))
                throw winrt::hresult_access_denied();
            prior = row; found = true; break;
        }
        if (!found)
        {
            if (!initial || row.at("Phase") != "AttachIntent" || row.at("Revision") != 1 ||
                next["Mounts"].size() >= 4096) throw winrt::hresult_invalid_argument();
            RequireUnreferenced(row.at("DiskId").get<std::string>());
            next["Mounts"].push_back(row);
        }
        next["Revision"] = revision + 1; Validate(next); Value = std::move(next);
    }
    static BaseOSMountCatalog Read(Store& store)
    {
        return BaseOSMountCatalog(ReadBaseOSMetadata(store, L"baseos-mounts.json", BaseOSMountCatalog().Snapshot()));
    }
    void Publish(Store& store) const
    {
        Validate(Value); store.WriteMetadata(store.RootPath() / L"baseos-mounts.json", Value);
        if (Read(store).Snapshot() != Value) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
inline void RequireBaseOSVolumeExclusive(Store& store, std::string const& identity, std::string const& ownLease)
{
    if (identity.empty()) throw winrt::hresult_invalid_argument();
    auto mounts = BaseOSMountCatalog::Read(store);
    for (auto const& row : mounts.Snapshot().at("Mounts"))
        if (row.at("Id") != ownLease && row.at("Phase") != "Released" && row.at("MountIdentity") == identity)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto overlays = OverlayCatalog::Read(store); auto legacy = LegacyCatalog::Read(store);
    for (auto const* catalog : {&overlays.Snapshot(), &legacy.Snapshot()})
        for (auto const& row : catalog->at("Leases"))
            if (row.at("Phase") != "Released" && row.at("MountIdentity") == identity)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Another managed lease retains this volume identity.");
}
inline void RequireBaseOSLayerReadable(Store& store, std::string const& id)
{
    auto catalog = ReadBaseOSCatalog(store);
    for (auto const& row : catalog.Snapshot().at("Operations"))
        if (row.at("Resources").at("LayerId") == id && row.at("Phase") != "Ready")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The base OS layer requires recovery before read use.");
}
inline void RequireBaseOSUnreferenced(Store& store, std::string const& id, bool disk)
{
    ReadBaseOSCatalog(store).RequireUnreferenced(id, disk);
    if (disk) BaseOSMountCatalog::Read(store).RequireUnreferenced(id);
}
} // namespace NanaBox::HcsLayers
