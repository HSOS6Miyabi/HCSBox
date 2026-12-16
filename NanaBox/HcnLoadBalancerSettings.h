// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include "HcnNetworkOwnership.h"
#include <set>
#include <utility>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace NanaBox::HcnLoadBalancerSettings
{
    using Json = nlohmann::json;

    // HcnModifyLoadBalancer consumes HostComputeLoadBalancer, as used by
    // microsoft/hcsshim hcnloadbalancer.go Update (not a modify envelope).
    inline Json Writable(Json const& Properties)
    {
        if (!Properties.is_object()) throw std::invalid_argument("Expected load balancer properties.");
        Json Result = Json::object();
        for (auto Key : {"SchemaVersion", "Name", "HostComputeNetwork", "HostComputeEndpoints",
            "SourceVIP", "FrontendVIPs", "PortMappings", "Flags", "AdditionalParams"})
            if (Properties.contains(Key)) Result[Key] = Properties.at(Key);
        return Result;
    }

    inline bool SameId(std::string const& selected, Json const& properties)
    {
        auto key = HcnNetworkOwnership::GuidKey(selected);
        return !key.empty() && properties.contains("ID") && properties.at("ID").is_string() &&
            HcnNetworkOwnership::GuidKey(properties.at("ID").get<std::string>()) == key;
    }

    // The proof travels separately from native settings. Do not compare mutable
    // health/telemetry, or let missing identity evidence compare equal to itself.
    inline Json Snapshot(std::string const& selected, Json const& properties)
    {
        if (!SameId(selected, properties)) return nullptr;
        auto result = Writable(properties);
        result["ID"] = HcnNetworkOwnership::GuidKey(selected);
        if (properties.contains("Owner"))
        {
            if (!properties.at("Owner").is_string()) return nullptr;
            result["Owner"] = properties.at("Owner");
        }
        if (properties.contains("Version"))
        {
            auto const& version = properties.at("Version");
            if (!version.is_number_integer() || version < 0) return nullptr;
            result["Version"] = version;
        }
        return result;
    }

    inline bool MatchesSnapshot(std::string const& selected, Json const& expected, Json const& properties)
    {
        return expected.is_object() && expected == Snapshot(selected, properties);
    }

    // Only an explicit Inspect arms a single edit. A background refresh may
    // revoke the snapshot, never create one or upgrade expert-only to guided.
    class EditSession
    {
        Json m_Expected;
        bool m_Guided = false;

        static Json Inspected(std::string const& selected, Json const& result)
        {
            if (!result.is_object() || !result.value("Success", true) || result.value("Kind", "") != "LoadBalancer" ||
                !result.value("Managed", false) || !result.contains("ModificationCapability") ||
                !result.at("ModificationCapability").value("Supported", false) || !result.contains("Properties") ||
                HcnNetworkOwnership::GuidKey(result.value("Id", "")) != HcnNetworkOwnership::GuidKey(selected))
                return nullptr;
            return Snapshot(selected, result.at("Properties"));
        }

    public:
        void Clear() { m_Expected = nullptr; m_Guided = false; }

        std::string Id() const { return m_Expected.is_object() ? m_Expected.at("ID").get<std::string>() : std::string{}; }

        void Inspect(std::string const& selected, Json const& result, bool guided)
        {
            Clear();
            m_Expected = Inspected(selected, result);
            m_Guided = guided;
        }

        bool Refresh(Json const& result)
        {
            if (m_Expected.is_null()) return true;
            try { if (m_Expected == Inspected(Id(), result)) return true; }
            catch (Json::exception const&) {}
            Clear();
            return false;
        }

        Json Take(std::string const& selected, bool expert)
        {
            auto available = (expert || m_Guided) && SameId(selected, m_Expected);
            auto copy = std::move(m_Expected);
            Clear();
            return available ? std::move(copy) : Json(nullptr);
        }
    };

    // A stale registry entry is not sufficient for the requested backends.
    template<class Lookup>
    bool VerifyEndpoints(Json const& settings, Lookup lookup)
    {
        if (!settings.contains("HostComputeEndpoints")) return false;
        auto const& endpoints = settings.at("HostComputeEndpoints");
        if (!endpoints.is_array() || endpoints.empty()) return false;
        std::set<std::string> seen;
        for (auto const& endpoint : endpoints)
        {
            if (!endpoint.is_string()) return false;
            auto key = HcnNetworkOwnership::GuidKey(endpoint.get<std::string>());
            if (key.empty() || !seen.insert(key).second) return false;
            auto current = lookup(key);
            if (!SameId(key, current) || !current.contains("Owner") ||
                current.at("Owner") != "NanaBox.ResourceManager") return false;
        }
        return true;
    }

    // Null means the result is not safe to publish. A verified ID/owner is
    // separate from evidence that the requested values actually took effect.
    inline Json Readback(std::string const& selected, Json const& expected, Json const& requested,
        Json const& properties, bool registered)
    {
        if (!registered || !SameId(selected, expected) || !SameId(selected, properties) ||
            expected.contains("Owner") != properties.contains("Owner") ||
            (expected.contains("Owner") && (!properties.at("Owner").is_string() ||
                expected.at("Owner") != properties.at("Owner")))) return nullptr;

        bool different = false, missing = false;
        for (auto const& field : requested.items())
        {
            if (!properties.contains(field.key())) { missing = true; continue; }
            auto const& actual = properties.at(field.key());
            if (field.key() == "HostComputeEndpoints" && actual.is_array() && field.value().is_array() &&
                actual.size() == field.value().size())
            {
                for (std::size_t i = 0; i < actual.size(); ++i)
                {
                    auto const& id = actual.at(i);
                    if (!id.is_string() || !field.value().at(i).is_string()) { missing = true; continue; }
                    auto key = HcnNetworkOwnership::GuidKey(id.get<std::string>());
                    if (key.empty() || key != HcnNetworkOwnership::GuidKey(field.value().at(i).get<std::string>()))
                        different = true;
                }
            }
            else if (actual != field.value()) different = true;
        }
        return {{"Scope", "ExplicitLoadBalancerFields"},
            {"Status", different ? "Differs" : missing ? "Unavailable" : "Matches"}};
    }

    struct GuidedFields
    {
        std::string Frontend;
        std::uint32_t Protocol;
        std::uint16_t ExternalPort, InternalPort;
    };

    inline GuidedFields ReadGuided(Json const& Properties)
    {
        auto const& Vips = Properties.at("FrontendVIPs");
        auto const& Mappings = Properties.at("PortMappings");
        if (!Vips.is_array() || Vips.empty() || !Mappings.is_array() || Mappings.empty())
            throw std::invalid_argument("Guided editing requires a frontend and port mapping; use expert settings.");
        auto const& Mapping = Mappings.at(0);
        // Validate before narrowing; a malformed provider value must not turn
        // into an apparently valid first mapping in the guided editor.
        auto const& Protocol = Mapping.at("Protocol");
        if (!Protocol.is_number_integer() || (Protocol != 6 && Protocol != 17))
            throw std::invalid_argument("Guided editing requires TCP or UDP; use expert settings.");
        auto Port = [&](char const* name)
        {
            auto const& value = Mapping.at(name);
            if (!value.is_number_integer() || value < 1 || value > 65535)
                throw std::invalid_argument("Guided editing requires ports from 1 through 65535.");
            return value.get<std::uint16_t>();
        };
        return {Vips.at(0).get<std::string>(), Protocol.get<std::uint32_t>(), Port("ExternalPort"), Port("InternalPort")};
    }

    inline Json BuildGuided(Json const& Properties, Json const& Endpoints,
        std::string const& Frontend, std::uint32_t Protocol,
        std::uint32_t ExternalPort, std::uint32_t InternalPort)
    {
        (void)ReadGuided(Properties);
        if (!Endpoints.is_array() || Endpoints.empty() || (Protocol != 6 && Protocol != 17) ||
            !ExternalPort || ExternalPort > 65535 || !InternalPort || InternalPort > 65535)
            throw std::invalid_argument("Invalid guided load balancer settings.");
        auto Result = Writable(Properties);
        Result["HostComputeEndpoints"] = Endpoints;
        Result["FrontendVIPs"][0] = Frontend;
        auto& Mapping = Result["PortMappings"][0];
        Mapping["Protocol"] = Protocol;
        Mapping["ExternalPort"] = ExternalPort;
        Mapping["InternalPort"] = InternalPort;
        // Keep all further VIPs/mappings and unedited mapping flags/distribution,
        // together with SourceVIP, LB flags and the original schema version.
        return Result;
    }

    inline Json Capability(Json const& Response)
    {
        // vmcompute!HNSCall GET /globals/version returns an HNS response envelope.
        if (!Response.is_object() || !Response.at("Success").is_boolean() ||
            !Response.at("Success").get<bool>())
            throw std::invalid_argument("HNS version query did not succeed.");
        auto const& Version = Response.at("Output");
        auto Major = Version.at("Major");
        auto Minor = Version.at("Minor");
        if (!Major.is_number_unsigned() && !(Major.is_number_integer() && Major.get<std::int64_t>() >= 0))
            throw std::invalid_argument("Invalid HNS major version.");
        if (!Minor.is_number_unsigned() && !(Minor.is_number_integer() && Minor.get<std::int64_t>() >= 0))
            throw std::invalid_argument("Invalid HNS minor version.");
        auto MajorValue = Major.get<std::uint64_t>(), MinorValue = Minor.get<std::uint64_t>();
        // microsoft/hcsshim hcnglobals.go: ModifyLoadbalancerVersion >= 15.4.
        return {{"Supported", MajorValue > 15 || (MajorValue == 15 && MinorValue >= 4)},
            {"Version", Version}};
    }
}
