// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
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
        auto Protocol = Mapping.at("Protocol").get<std::uint32_t>();
        // Numeric values are the representation used by the native HCN client.
        if (Protocol != 6 && Protocol != 17)
            throw std::invalid_argument("Guided editing requires TCP or UDP; use expert settings.");
        auto External = Mapping.at("ExternalPort").get<std::uint32_t>();
        auto Internal = Mapping.at("InternalPort").get<std::uint32_t>();
        if (!External || External > 65535 || !Internal || Internal > 65535)
            throw std::invalid_argument("Guided editing requires ports from 1 through 65535.");
        return {Vips.at(0).get<std::string>(), Protocol,
            static_cast<std::uint16_t>(External), static_cast<std::uint16_t>(Internal)};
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
