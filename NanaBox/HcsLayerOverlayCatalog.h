// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"

namespace NanaBox::HcsLayers
{
// This single ledger retains both disk and parent references. All admission
// paths read it under Store's process-held lock before changing those objects.
class OverlayCatalog
{
    using Json = nlohmann::json;
    Json Value;
    static void CanonicalId(Json const& value)
    {
        auto id = value.get<std::string>();
        if (CanonicalNativeCheckpointId(id) != id) throw winrt::hresult_invalid_argument();
    }
    static void Identity(Json const& value)
    {
        auto text = value.get<std::string>(); auto separator = text.find(':');
        if (separator == std::string::npos || separator == 0 || separator > 20 || text.size() != separator + 33 ||
            (separator > 1 && text[0] == '0')) throw winrt::hresult_invalid_argument();
        std::uint64_t serial = 0;
        for (std::size_t index = 0; index < separator; ++index)
        {
            auto digit = text[index];
            if (digit < '0' || digit > '9' || serial > (UINT64_MAX - static_cast<unsigned>(digit - '0')) / 10)
                throw winrt::hresult_invalid_argument();
            serial = serial * 10 + static_cast<unsigned>(digit - '0');
        }
        bool nonzero = false;
        for (std::size_t index = separator + 1; index < text.size(); ++index)
        {
            auto digit = text[index];
            if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'))) throw winrt::hresult_invalid_argument();
            nonzero = nonzero || digit != '0';
        }
        if (!nonzero) throw winrt::hresult_invalid_argument();
    }
public:
    explicit OverlayCatalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Leases", Json::array()}})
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
            CanonicalId(item.at("Id")); CanonicalId(item.at("DiskId")); CanonicalId(item.at("OperationId"));
            if (!ids.emplace(item.at("Id").get<std::string>()).second) throw winrt::hresult_invalid_argument();
            auto phase = item.at("Phase").get<std::string>();
            auto stage = item.at("Stage").get<std::string>();
            auto operation = item.at("Operation").get<std::string>();
            if ((phase != "Pending" && phase != "Ready" && phase != "Uncertain" && phase != "Released") ||
                (stage != "Reserved" && stage != "MountIntent" && stage != "Mounted" && stage != "AttachIntent" &&
                 stage != "Attached" && stage != "DetachIntent" && stage != "OverlayDetached" && stage != "DiskDetachIntent" && stage != "Detached") ||
                (operation != "Acquire" && operation != "Release" && operation != "Recover") ||
                (item.at("FilterType") != "WCIFS" && item.at("FilterType") != "UnionFS"))
                throw winrt::hresult_invalid_argument();
            if (!item.at("Parents").is_array() || item.at("Parents").empty() || item.at("Parents").size() > 128 ||
                !item.at("Owners").is_array() || item.at("Owners").size() > 4096 ||
                (phase == "Released" ? !item.at("Owners").empty() || stage != "Detached" : item.at("Owners").empty()) ||
                (phase != "Released" && stage == "Detached") ||
                (phase == "Ready" && (stage != "Attached" || operation != "Acquire")) ||
                (phase != "Ready" && item.at("Owners").size() > 1) ||
                (phase == "Released" && operation == "Acquire") ||
                (operation == "Acquire" && (stage == "DetachIntent" || stage == "OverlayDetached" || stage == "DiskDetachIntent")) ||
                (operation == "Release" && (stage == "Reserved" || stage == "MountIntent" || stage == "Mounted" || stage == "AttachIntent")))
                throw winrt::hresult_invalid_argument();
            std::set<std::string> parents, owners;
            for (auto const& id : item.at("Parents")) { CanonicalId(id); if (!parents.emplace(id.get<std::string>()).second) throw winrt::hresult_invalid_argument(); }
            for (auto const& id : item.at("Owners")) { CanonicalId(id); if (!owners.emplace(id.get<std::string>()).second) throw winrt::hresult_invalid_argument(); }
            if (phase != "Released" && !disks.emplace(item.at("DiskId").get<std::string>()).second) throw winrt::hresult_invalid_argument();
            if (!item.at("DiskIdentity").is_string() || item.at("DiskIdentity").get<std::string>().empty() ||
                !item.at("MountPath").is_string() || item.at("MountPath").get<std::string>().size() > 128 ||
                !item.at("MountIdentity").is_string() || item.at("MountIdentity").get<std::string>().size() > 256 ||
                !item.at("DirectoryWitness").is_object()) throw winrt::hresult_invalid_argument();
            Identity(item.at("DiskIdentity"));
            auto const& witness = item.at("DirectoryWitness");
            if (witness.size() != 3 || witness.at("Version") != 1 || witness.at("LayerId") != item.at("DiskId"))
                throw winrt::hresult_invalid_argument();
            Identity(witness.at("DirectoryIdentity"));
            auto mount = item.at("MountPath").get<std::string>();
            auto identity = item.at("MountIdentity").get<std::string>();
            if (mount.empty() != identity.empty()) throw winrt::hresult_invalid_argument();
            bool early = stage == "Reserved" || stage == "MountIntent";
            if ((early && !mount.empty()) || (!early && stage != "Detached" && mount.empty())) throw winrt::hresult_invalid_argument();
            if (!mount.empty())
            {
                if (mount.size() != 49 || mount.compare(0, 11, "\\\\?\\Volume{") || mount[47] != '}' || mount[48] != '\\')
                    throw winrt::hresult_invalid_argument();
                CanonicalId(Json(mount.substr(11, 36))); Identity(item.at("MountIdentity"));
            }
            auto result = Unsigned(item.at("LastHResult"));
            if (result > UINT32_MAX || (phase == "Uncertain" && !(result & 0x80000000ULL)) ||
                ((phase == "Ready" || phase == "Released") && result != 0)) throw winrt::hresult_invalid_argument();
        }
    }
    Json const& Snapshot() const { return Value; }
    Json& Find(std::string const& id)
    {
        for (auto& item : Value["Leases"]) if (item.at("Id") == id) return item;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void Advance(std::uint64_t revision)
    {
        auto current = Unsigned(Value.at("Revision"));
        if (current != revision) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (current == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        Value["Revision"] = current + 1;
    }
    void Add(Json item, std::uint64_t revision)
    {
        if (Value.at("Leases").size() >= 4096) throw winrt::hresult_invalid_argument();
        auto next = *this;
        next.Advance(revision); next.Value["Leases"].push_back(std::move(item)); Validate(next.Value);
        Value = std::move(next.Value);
    }
    void RequireUnreferenced(std::string const& id, bool disk) const
    {
        for (auto const& lease : Value.at("Leases")) if (lease.at("Phase") != "Released")
        {
            bool retained = disk ? lease.at("DiskId") == id :
                std::find(lease.at("Parents").begin(), lease.at("Parents").end(), Json(id)) != lease.at("Parents").end();
            if (retained) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"An active or uncertain overlay lease retains this resource.");
        }
    }
    static OverlayCatalog Read(Store& store)
    {
        auto path = store.RootPath() / L"overlays.json";
        if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            auto error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND) return OverlayCatalog();
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        return OverlayCatalog(Json::parse(RuntimeStorage::ReadProtectedText(path, 4 * 1024 * 1024)));
    }
    void Publish(Store& store) const
    {
        Validate(Value); store.WriteMetadata(store.RootPath() / L"overlays.json", Value);
        if (Read(store).Snapshot() != Value) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
} // namespace NanaBox::HcsLayers
