// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnEndpointKinds.h"
#include "HcnNetworkOwnership.h"
#include <cstddef>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace NanaBox::HcnNamespaceEndpointMembership
{
    using Json = nlohmann::json;
    constexpr std::size_t MaximumProperties = 1024 * 1024;

    inline void Require(bool condition, char const* message)
    {
        if (!condition) throw std::invalid_argument(message);
    }

    inline std::string Guid(Json const& value)
    {
        Require(value.is_string(), "HCN identity is not a GUID string.");
        auto key = HcnNetworkOwnership::GuidKey(value.get<std::string>());
        Require(!key.empty(), "HCN identity is missing or invalid.");
        return key;
    }

    struct Request
    {
        std::string Endpoint;
        bool Add;
        Json Payload() const
        {
            return {{"ResourceType", "Endpoint"}, {"RequestType", Add ? "Add" : "Remove"},
                {"Settings", {{"EndpointId", "{" + Endpoint + "}"}}}};
        }
    };

    inline Request Parse(Json const& data)
    {
        Require(data.is_object() && data.size() == 3 && data.at("ResourceType") == "Endpoint",
            "Only Endpoint Add or Remove is supported here.");
        auto const& verb = data.at("RequestType");
        auto const& settings = data.at("Settings");
        Require(verb == "Add" || verb == "Remove", "Choose Add or Remove for endpoint membership.");
        Require(settings.is_object() && settings.size() == 1, "Only EndpointId is accepted.");
        return {Guid(settings.at("EndpointId")), verb == "Add"};
    }

    struct Observation
    {
        Json Properties;
        bool Registered = false;
    };

    inline void VerifyNamespace(std::string const& id, Json const& properties, bool registered)
    {
        Require(registered && properties.is_object() && Guid(properties.at("ID")) == id,
            "Cannot verify the selected managed namespace.");
        Require(properties.at("Type") == "Host" || properties.at("Type") == "Guest",
            "Only explicitly managed Host and Guest namespaces support endpoint membership edits.");
        Require(!properties.contains("Owner") || properties.at("Owner").is_string(), "Malformed namespace owner.");
        Require(properties.dump().size() <= MaximumProperties, "Namespace properties exceed the inspection bound.");
    }

    inline std::set<std::string> Members(Json const& properties)
    {
        std::set<std::string> result;
        if (!properties.contains("Resources")) return result; // HCN can omit an empty list.
        auto const& resources = properties.at("Resources");
        Require(resources.is_array() && resources.size() <= 4096, "Namespace membership is malformed or too large.");
        for (auto const& resource : resources)
        {
            Require(resource.is_object() && resource.contains("Type") && resource.at("Type").is_string(),
                "Namespace resource type is malformed.");
            if (resource.at("Type") == "Endpoint")
                Require(result.insert(Guid(resource.at("Data").at("ID"))).second, "Duplicate endpoint in namespace membership.");
        }
        return result;
    }

    inline bool VerifiedInspection(std::string const& selected, Json const& result)
    {
        try
        {
            auto id = Guid(selected);
            if (!result.is_object() || !result.value("Success", true) || result.value("Kind", "") != "Namespace" ||
                Guid(result.at("Id")) != id) return false;
            auto const& properties = result.at("Properties");
            VerifyNamespace(id, properties, result.value("Managed", false));
            (void)Members(properties);
            return true;
        }
        catch (std::exception const&) { return false; }
    }

    struct Endpoint
    {
        std::string Network, Namespace;
        HcnEndpointKinds::Location Location;
    };

    inline Endpoint ReadEndpoint(std::string const& id, Observation const& observation)
    {
        auto const& properties = observation.Properties;
        Require(observation.Registered && properties.is_object() && Guid(properties.at("ID")) == id &&
            properties.contains("Owner") && properties.at("Owner") == "NanaBox.ResourceManager",
            "Cannot verify the selected managed endpoint's identity and owner.");
        auto location = HcnEndpointKinds::Classify(properties);
        Require(location != HcnEndpointKinds::Location::Unknown, "Endpoint location is malformed.");
        std::string space;
        if (properties.contains("HostComputeNamespace"))
        {
            auto const& value = properties.at("HostComputeNamespace");
            Require(value.is_string(), "Endpoint namespace association is malformed.");
            if (value != "" && value != "00000000-0000-0000-0000-000000000000" &&
                value != "{00000000-0000-0000-0000-000000000000}") space = Guid(value);
        }
        return {Guid(properties.at("HostComputeNetwork")), std::move(space), location};
    }

    // Apply calls preflight exactly once with properties from its held native
    // handle, before modifying that same handle. Nothing here retries a call.
    template<class QueryEndpoint, class Apply, class QueryNamespace>
    Json Execute(std::string const& selected, Json const& expected, Request const& request,
        QueryEndpoint queryEndpoint, Apply apply, QueryNamespace queryNamespace)
    {
        Require(expected.is_object(), "Inspect the managed namespace before editing endpoint membership.");
        auto id = Guid(selected);
        auto endpoint = ReadEndpoint(request.Endpoint, queryEndpoint(request.Endpoint));
        std::set<std::string> expectedMembers;
        apply(request.Payload(), [&](Observation const& current)
        {
            VerifyNamespace(id, current.Properties, current.Registered);
            Require(current.Properties == expected, "Namespace changed after inspection; inspect again.");
            auto const freshEndpoint = ReadEndpoint(request.Endpoint, queryEndpoint(request.Endpoint));
            Require(freshEndpoint.Network == endpoint.Network && freshEndpoint.Namespace == endpoint.Namespace &&
                freshEndpoint.Location == endpoint.Location,
                "Endpoint changed during namespace preflight; inspect again.");
            expectedMembers = Members(current.Properties);
            if (request.Add)
            {
                Require(endpoint.Namespace.empty() && expectedMembers.insert(request.Endpoint).second,
                    "Endpoint already has a namespace or an association could not be ruled out; inspect before adding.");
            }
            else
            {
                Require(endpoint.Namespace == id && expectedMembers.erase(request.Endpoint) == 1,
                    "Endpoint is not verified as a member of the selected namespace.");
            }
        });

        Json result = {{"Applied", true}, {"ReadbackSucceeded", false}, {"MembershipVerified", false}};
        try
        {
            auto after = queryNamespace();
            VerifyNamespace(id, after.Properties, after.Registered);
            Require(after.Properties.at("Type") == expected.at("Type") &&
                after.Properties.contains("Owner") == expected.contains("Owner") &&
                (!expected.contains("Owner") || after.Properties.at("Owner") == expected.at("Owner")),
                "Namespace identity changed after successful modification.");
            auto currentEndpoint = ReadEndpoint(request.Endpoint, queryEndpoint(request.Endpoint));
            Require(currentEndpoint.Network == endpoint.Network && currentEndpoint.Location == endpoint.Location,
                "Endpoint identity changed after successful modification.");
            auto members = Members(after.Properties);
            auto verified = members == expectedMembers && currentEndpoint.Namespace == (request.Add ? id : std::string{});
            result["MembershipVerified"] = verified;
            if (!verified) result["Notice"] = "HCN accepted the change, but the endpoint membership did not match on readback. Inspect before retrying.";
            result["Properties"] = std::move(after.Properties);
            result["ReadbackSucceeded"] = true;
        }
        catch (std::exception const& error) { result["ReadbackError"] = error.what(); }
        catch (...) { result["ReadbackError"] = "HCN applied the change, but ownership or membership readback failed. Inspect before retrying."; }
        return result;
    }
}
