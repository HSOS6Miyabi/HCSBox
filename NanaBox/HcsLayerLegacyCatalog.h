// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"

namespace NanaBox::HcsLayers
{
// Legacy hive ownership is independent of overlay/filter state. This ledger
// retains the scratch disk and antecedents until observed disk detachment.
class LegacyCatalog
{
    using Json = nlohmann::json;
    Json Value;
    static void Id(Json const& value)
    {
        auto id = value.get<std::string>();
        if (CanonicalNativeCheckpointId(id) != id) throw winrt::hresult_invalid_argument();
    }
public:
    static void Identity(Json const& value)
    {
        auto text = value.get<std::string>(); auto separator = text.find(':');
        if (separator == text.npos || separator == 0 || separator > 20 || text.size() != separator + 33 ||
            (separator > 1 && text[0] == '0')) throw winrt::hresult_invalid_argument();
        std::uint64_t serial = 0;
        for (std::size_t index = 0; index < separator; ++index)
        {
            auto digit = text[index];
            if (digit < '0' || digit > '9' || serial > (UINT64_MAX - static_cast<unsigned>(digit - '0')) / 10) throw winrt::hresult_invalid_argument();
            serial = serial * 10 + static_cast<unsigned>(digit - '0');
        }
        bool nonzero = false;
        for (std::size_t index = separator + 1; index < text.size(); ++index)
        {
            auto ch = text[index];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) throw winrt::hresult_invalid_argument();
            nonzero = nonzero || ch != '0';
        }
        if (!nonzero) throw winrt::hresult_invalid_argument();
    }
    static void Witness(Json const& witness, Json const& id)
    {
        if (!witness.is_object() || witness.size() != 3 || witness.at("Version") != 1 || witness.at("LayerId") != id)
            throw winrt::hresult_invalid_argument();
        Identity(witness.at("DirectoryIdentity"));
    }
    explicit LegacyCatalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Leases", Json::array()}})
        : Value(std::move(value)) { Validate(Value); }
    static void Validate(Json const& value)
    {
        if (!value.is_object() || value.size() != 3 || value.at("Version") != 1 ||
            !value.at("Leases").is_array() || value.at("Leases").size() > 4096) throw winrt::hresult_invalid_argument();
        (void)Unsigned(value.at("Revision"));
        std::set<std::string> ids, disks;
        for (auto const& item : value.at("Leases"))
        {
            if (!item.is_object() || item.size() != 14) throw winrt::hresult_invalid_argument();
            Id(item.at("Id")); Id(item.at("DiskId")); Id(item.at("OperationId"));
            if (item.at("Id") == item.at("DiskId") || !ids.emplace(item.at("Id").get<std::string>()).second) throw winrt::hresult_invalid_argument();
            auto phase = item.at("Phase").get<std::string>(), stage = item.at("Stage").get<std::string>(), operation = item.at("Operation").get<std::string>();
            if ((phase != "Pending" && phase != "Ready" && phase != "Uncertain" && phase != "Released") ||
                (stage != "Reserved" && stage != "HiveIntent" && stage != "HiveReady" && stage != "MountIntent" && stage != "Mounted" &&
                 stage != "InitializeIntent" && stage != "Initialized" && stage != "ExportIntent" && stage != "DiskDetachIntent" && stage != "Detached") ||
                (operation != "Initialize" && operation != "Export" && operation != "Release" && operation != "Recover")) throw winrt::hresult_invalid_argument();
            if (!item.at("Owners").is_array() || item.at("Owners").size() > 4096 ||
                !item.at("Parents").is_array() || item.at("Parents").empty() || item.at("Parents").size() > 128 ||
                (phase == "Released" ? !item.at("Owners").empty() || stage != "Detached" : item.at("Owners").empty() || stage == "Detached") ||
                (phase != "Ready" && item.at("Owners").size() > 1) ||
                (phase == "Ready" && (stage != "Initialized" || (operation != "Initialize" && operation != "Export"))) ||
                (phase == "Released" && operation != "Release" && operation != "Recover")) throw winrt::hresult_invalid_argument();
            bool early = stage == "Reserved" || stage == "HiveIntent" || stage == "HiveReady" || stage == "MountIntent";
            if ((operation == "Export" && stage != "ExportIntent" && stage != "Initialized") ||
                (operation == "Release" && stage != "Initialized" && stage != "DiskDetachIntent" && stage != "Detached") ||
                (operation == "Initialize" && (stage == "ExportIntent" || stage == "DiskDetachIntent" || stage == "Detached")))
                throw winrt::hresult_invalid_argument();
            std::set<std::string> owners, parents;
            for (auto const& id : item.at("Owners")) { Id(id); if (!owners.emplace(id.get<std::string>()).second) throw winrt::hresult_invalid_argument(); }
            for (auto const& id : item.at("Parents")) { Id(id); if (id == item.at("Id") || id == item.at("DiskId") || !parents.emplace(id.get<std::string>()).second) throw winrt::hresult_invalid_argument(); }
            if (phase != "Released" && !disks.emplace(item.at("DiskId").get<std::string>()).second) throw winrt::hresult_invalid_argument();
            Identity(item.at("DiskIdentity")); Witness(item.at("DirectoryWitness"), item.at("DiskId"));
            if (item.at("HiveWitness").is_null())
            {
                if (stage != "Reserved" && stage != "HiveIntent" && stage != "Detached") throw winrt::hresult_invalid_argument();
            }
            else
            {
                Witness(item.at("HiveWitness"), item.at("Id"));
                if (stage == "Reserved" || stage == "HiveIntent") throw winrt::hresult_invalid_argument();
            }
            auto mount = item.at("MountPath").get<std::string>(), identity = item.at("MountIdentity").get<std::string>();
            if (mount.empty() != identity.empty() || (early && !mount.empty()) || (!early && stage != "Detached" && mount.empty())) throw winrt::hresult_invalid_argument();
            if (!mount.empty())
            {
                if (mount.size() != 49 || mount.compare(0, 11, "\\\\?\\Volume{") || mount[47] != '}' || mount[48] != '\\') throw winrt::hresult_invalid_argument();
                Id(Json(mount.substr(11, 36))); Identity(item.at("MountIdentity"));
                if (item.at("HiveWitness").is_null()) throw winrt::hresult_invalid_argument();
            }
            auto result = Unsigned(item.at("LastHResult"));
            if (result > UINT32_MAX || (phase == "Uncertain" && !(result & 0x80000000ULL)) ||
                ((phase == "Ready" || phase == "Released") && result != 0)) throw winrt::hresult_invalid_argument();
        }
    }
    Json const& Snapshot() const { return Value; }
    Json const& Find(std::string const& id) const
    {
        for (auto const& item : Value.at("Leases")) if (item.at("Id") == id) return item;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void PublishRecord(Json item, std::uint64_t revision, std::string const& expectedOperationId = {})
    {
        auto current = Unsigned(Value.at("Revision"));
        if (current != revision) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (current == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        auto next = Value; bool found = false;
        for (auto& previous : next["Leases"]) if (previous.at("Id") == item.at("Id"))
        {
            if (expectedOperationId.empty() || previous.at("OperationId") != expectedOperationId) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            // Resource enrollment and evidence cannot be changed by refcount,
            // export, release or recovery. Initial creation may add evidence.
            for (auto key : {"DiskId", "Parents", "DiskIdentity", "DirectoryWitness"})
                if (previous.at(key) != item.at(key)) throw winrt::hresult_access_denied();
            for (auto key : {"HiveWitness", "MountPath", "MountIdentity"})
                if (!previous.at(key).is_null() && previous.at(key) != "" && previous.at(key) != item.at(key)) throw winrt::hresult_access_denied();
            previous = item; found = true; break;
        }
        if (!found)
        {
            if (!expectedOperationId.empty() || next.at("Leases").size() >= 4096) throw winrt::hresult_invalid_argument();
            if (item.at("Phase") != "Pending" || item.at("Stage") != "Reserved" || item.at("Operation") != "Initialize" || item.at("Owners").size() != 1)
                throw winrt::hresult_invalid_argument(L"New legacy leases require an owned initialization reservation.");
            next["Leases"].push_back(std::move(item));
        }
        next["Revision"] = current + 1; Validate(next); Value = std::move(next);
    }
    void RequireUnreferenced(std::string const& id, bool disk) const
    {
        for (auto const& item : Value.at("Leases")) if (item.at("Phase") != "Released")
            if (disk ? item.at("DiskId") == id : std::find(item.at("Parents").begin(), item.at("Parents").end(), Json(id)) != item.at("Parents").end())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A legacy writable lease retains this resource.");
    }
    static LegacyCatalog Read(Store& store)
    {
        auto path = store.RootPath() / L"legacy.json";
        if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        { auto error = ::GetLastError(); if (error == ERROR_FILE_NOT_FOUND) return LegacyCatalog(); winrt::throw_hresult(HRESULT_FROM_WIN32(error)); }
        return LegacyCatalog(Json::parse(RuntimeStorage::ReadProtectedText(path, 4 * 1024 * 1024)));
    }
    void Publish(Store& store) const
    {
        Validate(Value); store.WriteMetadata(store.RootPath() / L"legacy.json", Value);
        if (Read(store).Snapshot() != Value) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
} // namespace NanaBox::HcsLayers
