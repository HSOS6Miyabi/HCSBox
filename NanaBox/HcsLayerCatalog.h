// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsNamespaceIdentity.h"
#include <map>
#include <algorithm>

namespace NanaBox::HcsLayers
{
// Persistent operation state. The backend must publish Begin before invoking
// native storage APIs. An interrupted call is uncertain, never silently retried.
class Catalog
{
    using Json = nlohmann::json;
    Json Value;
    static constexpr std::size_t MaxReferences = 4096;
    static std::string Id(Json const& value)
    {
        auto text = value.get<std::string>();
        if (CanonicalNativeCheckpointId(text) != text)
            throw winrt::hresult_invalid_argument();
        return text;
    }
    Json& Find(std::string const& id)
    {
        for (auto& layer : Value["Layers"])
            if (layer.at("Id") == id) return layer;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void Advance(std::uint64_t expected)
    {
        auto revision = Unsigned(Value.at("Revision"));
        if (revision != expected)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (revision == UINT64_MAX)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        Value["Revision"] = revision + 1;
    }
    static void ValidateFilterEvidence(Json const& layer)
    {
        auto const& op = layer.at("Operation");
        if (op != "AttachStorageFilter" && op != "DetachStorageFilter") return;
        auto const& phase = layer.at("Phase");
        auto const& refs = layer.at("References");
        bool const pending = phase == "Pending" || phase == "Uncertain";
        // Completion of the final detach clears its filter owner. Once Ready,
        // DetachStorageFilter is historical; later references are runtime
        // consumers and must survive validation and publication.
        if (layer.at("Kind") != "Writable" || !refs.is_array() ||
            (pending && refs.size() != 1) ||
            (!pending && (phase != "Ready" ||
                (op == "AttachStorageFilter" && refs.empty()))))
            throw winrt::hresult_invalid_argument(L"Storage filter evidence does not identify its exact owner.");
    }
public:
    explicit Catalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Layers", Json::array()}})
        : Value(std::move(value)) { Validate(Value); }
    static void Validate(Json const& value)
    {
        if (!value.is_object() || value.size() != 3 || value.at("Version") != 1 ||
            !value.at("Layers").is_array() || value.at("Layers").size() > 4096)
            throw winrt::hresult_invalid_argument(L"Unsupported HCS layer catalog.");
        (void)Unsigned(value.at("Revision"));
        std::map<std::string, std::size_t> order;
        std::size_t position = 0;
        for (auto const& layer : value.at("Layers"))
        {
            auto id = Id(layer.at("Id"));
            if (!order.emplace(id, position).second || layer.size() != 8)
                throw winrt::hresult_invalid_argument();
            auto kind = layer.at("Kind").get<std::string>();
            auto phase = layer.at("Phase").get<std::string>();
            if ((kind != "ReadOnly" && kind != "Writable" && kind != "LegacyWritable") ||
                (phase != "Pending" && phase != "Ready" && phase != "Uncertain" && phase != "Deleted"))
                throw winrt::hresult_invalid_argument();
            if (!layer.at("References").is_array() || layer.at("References").size() > MaxReferences ||
                !layer.at("Parents").is_array() || layer.at("Parents").size() > 128 ||
                !layer.at("Operation").is_string() || layer.at("Operation").get<std::string>().size() > 64)
                throw winrt::hresult_invalid_argument();
            if (!layer.at("OperationId").get<std::string>().empty()) (void)Id(layer.at("OperationId"));
            (void)Unsigned(layer.at("LastHResult"));
            ValidateFilterEvidence(layer);
            std::set<std::string> parents, references;
            for (auto const& parent : layer.at("Parents"))
            {
                auto key = Id(parent);
                auto found = order.find(key);
                if (!parents.emplace(key).second || found == order.end() || found->second >= position)
                    throw winrt::hresult_invalid_argument(L"Invalid HCS layer dependency order.");
                if (value.at("Layers").at(found->second).at("Phase") == "Deleted" && phase != "Deleted")
                    throw winrt::hresult_invalid_argument(L"A live layer cannot depend on a deleted layer.");
            }
            for (auto const& reference : layer.at("References"))
                if (!references.emplace(Id(reference)).second) throw winrt::hresult_invalid_argument();
            ++position;
        }
    }
    Json const& Snapshot() const { return Value; }
    std::string Create(std::string const& kind, std::vector<std::string> const& parents,
                       std::string const& operation, std::uint64_t revision)
    {
        auto next = Value;
        try
        {
            Advance(revision);
            if (kind != "ReadOnly" && kind != "Writable" && kind != "LegacyWritable")
                throw winrt::hresult_invalid_argument();
            for (auto const& parent : parents)
                if (Find(parent).at("Phase") != "Ready" || Find(parent).at("Kind") != "ReadOnly")
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Antecedent layers must be ready and immutable.");
            auto id = HcsNamespaceIdentity::NewKernelId();
            Value["Layers"].push_back({{"Id", id}, {"Kind", kind}, {"Parents", parents},
                {"References", Json::array()}, {"Phase", "Pending"}, {"Operation", operation},
                {"OperationId", HcsNamespaceIdentity::NewKernelId()}, {"LastHResult", 0}});
            Validate(Value); return id;
        }
        catch (...) { Value = std::move(next); throw; }
    }
    std::string Begin(std::string const& id, std::string const& operation, std::uint64_t revision)
    {
        auto& layer = Find(id);
        if (layer.at("Phase") != "Ready" || !layer.at("References").empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The layer is busy or requires recovery.");
        for (auto const& child : Value.at("Layers"))
            if (child.at("Phase") != "Deleted")
                for (auto const& parent : child.at("Parents"))
                    if (parent == id) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A child layer retains this layer.");
        if (operation.empty() || operation.size() > 64) throw winrt::hresult_invalid_argument();
        Advance(revision);
        auto nonce = HcsNamespaceIdentity::NewKernelId();
        layer["Phase"] = "Pending"; layer["Operation"] = operation; layer["OperationId"] = nonce;
        return nonce;
    }
    // A failed HRESULT is conservatively uncertain: native calls may have
    // changed disk state before failing. No automatic delete/retry is implied.
    void Complete(std::string const& id, std::string const& operationId, HRESULT result,
                  bool deletionConfirmed, std::uint64_t revision)
    {
        auto& layer = Find(id);
        if (layer.at("Phase") != "Pending" || layer.at("OperationId") != operationId)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (deletionConfirmed && (FAILED(result) || layer.at("Operation") != "Destroy"))
            throw winrt::hresult_invalid_argument();
        Advance(revision);
        layer["LastHResult"] = static_cast<std::uint32_t>(result);
        layer["Phase"] = FAILED(result) || (layer.at("Operation") == "Destroy" && !deletionConfirmed) ? "Uncertain" : deletionConfirmed ? "Deleted" : "Ready";
    }
    // Internal receipt-backed reconciliation only. The backend verifies the
    // exact protected helper receipt and process terminal identity first.
    void CompleteRecoveredOCIImport(std::string const& id, std::string const& nonce, std::uint64_t revision)
    {
        auto& layer = Find(id);
        if (layer.at("Kind") != "ReadOnly" || !layer.at("References").empty() ||
            layer.at("Operation") != "ImportOCI" || layer.at("OperationId") != nonce ||
            (layer.at("Phase") != "Pending" && layer.at("Phase") != "Uncertain"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Advance(revision); layer["Phase"] = "Ready"; layer["LastHResult"] = 0;
        Validate(Value);
    }
    // Explicit discard of a failed scratch operation. This never declares the
    // failed format/create successful and is not used for container layers.
    std::string BeginDiscard(std::string const& id, std::string const& expectedOperationId, std::uint64_t revision)
    {
        (void)Id(expectedOperationId);
        auto& disk=Find(id);
        if(disk.at("OperationId")!=expectedOperationId)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto phase=disk.at("Phase").get<std::string>();
        auto operation=disk.at("Operation").get<std::string>();
        if((phase!="Pending"&&phase!="Uncertain")||disk.at("Kind")!="Writable"||
            !disk.at("Parents").empty()||!disk.at("References").empty()||
            (operation!="CreateVirtualDisk"&&operation!="FormatWritableVhd"&&operation!="Destroy"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Only an unreferenced failed scratch operation can be discarded.");
        for(auto const& child:Value.at("Layers"))
            if(child.at("Phase")!="Deleted")for(auto const& parent:child.at("Parents"))
                if(parent==id)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto nonce=HcsNamespaceIdentity::NewKernelId();
        Advance(revision);disk["Phase"]="Pending";disk["Operation"]="Destroy";disk["OperationId"]=nonce;
        return nonce;
    }
    void Reference(std::string const& id, std::string const& consumer, bool acquire, std::uint64_t revision)
    {
        (void)Id(consumer);
        if (Unsigned(Value.at("Revision")) != revision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto& layer = Find(id);
        if (layer.at("Phase") != "Ready") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        // A runtime consumer must not impersonate a filter owner, even when
        // both administrative requests happen to carry the same consumer UUID.
        if (layer.at("Operation") == "AttachStorageFilter")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Release the managed filter lease before acquiring runtime references.");
        auto& refs = layer["References"];
        auto found = std::find(refs.begin(), refs.end(), Json(consumer));
        if (acquire && found != refs.end()) return;
        if (!acquire && found == refs.end()) return;
        if (acquire && refs.size() >= MaxReferences)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_OPEN_FILES));
        // Stage any allocating operation before publishing the next revision.
        auto next = refs;
        if (acquire) next.push_back(consumer);
        else next.erase(next.begin() + (found - refs.begin()));
        Advance(revision);
        refs.swap(next);
    }
    // The exact pre-export parent rows are recorded in the OCI journal first.
    // A failed/crashed helper cannot make these parents readable again.
    void LeaseOCIParents(Json const& snapshots, std::string const& nonce, bool acquire, std::uint64_t revision)
    {
        (void)Id(nonce);
        if (!snapshots.is_array() || snapshots.size() > 4096) throw winrt::hresult_invalid_argument();
        auto saved = Value;
        try
        {
            Advance(revision);
            std::set<std::string> seen;
            for (auto const& original : snapshots)
            {
                auto id = Id(original.at("Id"));
                if (!seen.emplace(id).second || original.at("Kind") != "ReadOnly" || original.at("Phase") != "Ready" ||
                    !original.at("References").empty()) throw winrt::hresult_access_denied();
                auto leased = original;
                leased["Phase"] = "Uncertain"; leased["Operation"] = "OCIParentExport";
                leased["OperationId"] = nonce; leased["LastHResult"] = static_cast<std::uint32_t>(E_PENDING);
                auto& row = Find(id);
                if (acquire)
                {
                    if (row != original) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    row = std::move(leased);
                }
                else
                {
                    // Idempotence covers a crash after restoring rows but before
                    // publishing the completed OCI journal. Never overwrite drift.
                    if (row != leased && row != original) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    row = original;
                }
            }
            Validate(Value);
        }
        catch (...) { Value = std::move(saved); throw; }
    }
    struct FilterIntent { bool Native; std::string OperationId; };
    // A filter owns the writable directory for its entire attachment lifetime.
    // References and the native intent are published together in this catalog.
    FilterIntent BeginFilter(std::string const& id, std::string const& consumer,
        bool acquire, bool recover, std::string const& expectedOperationId, std::uint64_t revision)
    {
        (void)Id(consumer);
        if (Unsigned(Value.at("Revision")) != revision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto& layer = Find(id);
        auto& refs = layer["References"];
        auto found = std::find(refs.begin(), refs.end(), Json(consumer));
        auto phase = layer.at("Phase").get<std::string>();
        auto operation = layer.at("Operation").get<std::string>();
        if (layer.at("Kind") != "Writable") throw winrt::hresult_invalid_argument();
        for (auto const& child : Value.at("Layers"))
            if (child.at("Phase") != "Deleted") for (auto const& parent : child.at("Parents"))
                if (parent == id) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if (recover)
        {
            (void)Id(expectedOperationId);
            if (layer.at("OperationId") != expectedOperationId)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if (acquire || (phase != "Pending" && phase != "Uncertain") || refs.size() != 1 ||
                found == refs.end() || (operation != "AttachStorageFilter" && operation != "DetachStorageFilter"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Only the owner of a failed filter operation can recover it.");
        }
        else
        {
            if (phase != "Ready") throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if (!refs.empty() && operation != "AttachStorageFilter")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                    L"A runtime consumer still references this layer; it has no active filter lease.");
            if (acquire && found != refs.end()) return {false, layer.at("OperationId").get<std::string>()};
            if (!acquire && found == refs.end())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), L"The selected consumer does not own a filter lease.");
            if (acquire && !refs.empty())
            {
                if (refs.size() >= MaxReferences) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_OPEN_FILES));
                Advance(revision); refs.push_back(consumer);
                return {false, layer.at("OperationId").get<std::string>()};
            }
            if (!acquire && refs.size() > 1)
            {
                Advance(revision); refs.erase(found);
                return {false, layer.at("OperationId").get<std::string>()};
            }
        }
        auto nonce = HcsNamespaceIdentity::NewKernelId();
        Advance(revision);
        if (acquire) refs.push_back(consumer);
        layer["Phase"] = "Pending";
        layer["Operation"] = acquire ? "AttachStorageFilter" : "DetachStorageFilter";
        layer["OperationId"] = nonce;
        return {true, nonce};
    }
    void CompleteFilter(std::string const& id, std::string const& nonce, HRESULT result, std::uint64_t revision)
    {
        auto& layer = Find(id);
        auto operation = layer.at("Operation").get<std::string>();
        if (operation != "AttachStorageFilter" && operation != "DetachStorageFilter")
            throw winrt::hresult_invalid_argument();
        ValidateFilterEvidence(layer);
        Complete(id, nonce, result, false, revision);
        if (SUCCEEDED(result) && operation == "DetachStorageFilter") layer["References"] = Json::array();
    }
};
} // namespace NanaBox::HcsLayers
