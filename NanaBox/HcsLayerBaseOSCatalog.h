// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSRecord.h"

namespace NanaBox::HcsLayers
{
// Durable reservation ledger model. Store-backed Effects must hold the shared
// Store/admission lock, publish Snapshot(), flush and read it back before the
// next effect. Every row retains resources; there is intentionally no erase or
// release method without a separately proved managed teardown contract.
class BaseOSCatalog
{
    using Json = nlohmann::json;
    Json Value;
public:
    explicit BaseOSCatalog(Json value = {{"Version", 1}, {"Revision", 0}, {"Operations", Json::array()}})
        : Value(std::move(value)) { Validate(Value); }
    static void Validate(Json const& value)
    {
        if (!value.is_object() || value.size() != 3 || Unsigned(value.at("Version")) != 1 ||
            !value.at("Operations").is_array() || value.at("Operations").size() > 4096)
            throw winrt::hresult_invalid_argument();
        (void)Unsigned(value.at("Revision"));
        std::set<std::string> operations, resources, mounts, volumes;
        for (auto const& row : value.at("Operations"))
        {
            auto record = ParseBaseOSRecord(row);
            if (!operations.emplace(record.OperationId).second ||
                !resources.emplace(record.Resources.LayerId).second ||
                !resources.emplace(record.Resources.DiskId).second ||
                (!record.Resources.MountLeaseId.empty() && !mounts.emplace(record.Resources.MountLeaseId).second) ||
                (!record.Resources.MountIdentity.empty() && !volumes.emplace(record.Resources.MountIdentity).second))
                throw winrt::hresult_invalid_argument();
        }
    }
    Json const& Snapshot() const { return Value; }
    BaseOS::Record Find(std::string const& operationId) const
    {
        for (auto const& row : Value.at("Operations"))
            if (row.at("OperationId") == operationId) return ParseBaseOSRecord(row);
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    void RequireUnreferenced(std::string const& id, bool disk) const
    {
        for (auto const& row : Value.at("Operations"))
        {
            auto const& resources = row.at("Resources");
            if (resources.at(disk ? "DiskId" : "LayerId") == id)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A Base OS reservation retains this resource.");
        }
    }
    void RequireMountUnreferenced(std::string const& leaseId) const
    {
        if (leaseId.empty()) throw winrt::hresult_invalid_argument();
        for (auto const& row : Value.at("Operations"))
            if (row.at("Resources").at("MountLeaseId") == leaseId)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"A Base OS reservation retains this mounted-volume lease.");
    }
    void PublishRecord(BaseOS::Record const& record, std::uint64_t expectedCatalogRevision,
                       std::uint64_t previousRecordRevision, bool initial)
    {
        BaseOS::ValidateRecord(record);
        auto revision = Unsigned(Value.at("Revision"));
        if (revision != expectedCatalogRevision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if (revision == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        auto next = Value;
        auto found = next["Operations"].end();
        for (auto item = next["Operations"].begin(); item != next["Operations"].end(); ++item)
            if (item->at("OperationId") == record.OperationId) { found = item; break; }
        if (initial)
        {
            if (previousRecordRevision != 0 || record.Revision != 1 || record.State != BaseOS::Phase::Reserved ||
                found != next["Operations"].end() || next["Operations"].size() >= 4096)
                throw winrt::hresult_invalid_argument();
            RequireUnreferenced(record.Resources.LayerId, false);
            RequireUnreferenced(record.Resources.LayerId, true);
            RequireUnreferenced(record.Resources.DiskId, false);
            RequireUnreferenced(record.Resources.DiskId, true);
            if (!record.Resources.MountLeaseId.empty()) RequireMountUnreferenced(record.Resources.MountLeaseId);
            next["Operations"].push_back(SerializeBaseOSRecord(record));
        }
        else
        {
            if (found == next["Operations"].end()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            auto prior = ParseBaseOSRecord(*found);
            if (prior.Revision != previousRecordRevision || previousRecordRevision == UINT64_MAX ||
                record.Revision != previousRecordRevision + 1)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if (prior.Action != record.Action || !BaseOS::Same(prior.Settings, record.Settings) ||
                !BaseOS::Same(prior.Resources, record.Resources)) throw winrt::hresult_access_denied();
            bool allowed = (prior.State == BaseOS::Phase::Reserved &&
                (record.State == BaseOS::Phase::NativeIntent || record.State == BaseOS::Phase::Uncertain)) ||
                (prior.State == BaseOS::Phase::NativeIntent &&
                (record.State == BaseOS::Phase::NativeComplete || record.State == BaseOS::Phase::Uncertain)) ||
                (prior.State == BaseOS::Phase::NativeComplete && record.State == BaseOS::Phase::Ready);
            if (!allowed) throw winrt::hresult_illegal_method_call();
            *found = SerializeBaseOSRecord(record);
        }
        next["Revision"] = revision + 1;
        Validate(next); Value = std::move(next);
    }
};
} // namespace NanaBox::HcsLayers
