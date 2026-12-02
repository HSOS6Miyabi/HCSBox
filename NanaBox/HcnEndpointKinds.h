// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <cctype>

namespace NanaBox::HcnEndpointKinds
{
    using Json = nlohmann::json;
    constexpr std::uint32_t RemoteEndpoint = 1u;
    enum class Location { Local, Remote, Unknown };
    inline bool ReadFlags(Json const& properties, std::uint32_t& flags)
    {
        if (!properties.is_object()) return false;
        if (!properties.contains("Flags")) { flags = 0; return true; } // HCN omits default values
        auto const& value = properties.at("Flags");
        if (!value.is_number_integer() || value < 0 || value > UINT32_MAX) return false;
        flags = value.get<std::uint32_t>(); return true;
    }
    inline Location Classify(Json const& properties)
    {
        std::uint32_t flags = 0;
        if (!ReadFlags(properties, flags)) return Location::Unknown;
        return flags & RemoteEndpoint ? Location::Remote : Location::Local;
    }
    inline char const* Name(Location location)
    { return location == Location::Remote ? "Remote" : location == Location::Local ? "Local" : "Unknown"; }
    inline Json Describe(Json const& properties)
    {
        auto location = Classify(properties);
        Json result = {{"Location", Name(location)}, {"ClassificationValid", location != Location::Unknown},
            {"LocationChangeSupported", false}, {"SchemaMinimum", {{"Major", 2}, {"Minor", 0}}}};
        std::uint32_t flags = 0;
        if (ReadFlags(properties, flags)) { result["Flags"] = flags; result["RemoteEndpoint"] = (flags & RemoteEndpoint) != 0; }
        return result;
    }
    // Build/export checks admit the API invocation, not a guarantee that the selected
    // network or its controller supports a requested remote endpoint configuration.
    inline Json Capability(unsigned long build, bool exportsPresent)
    {
        bool admitted = build >= 17763 && exportsPresent;
        return {{"CreateApiAdmitted", admitted}, {"MinimumBuild", 17763}, {"ObservedBuild", build},
            {"NativeExportsPresent", exportsPresent}, {"SchemaMinimum", {{"Major", 2}, {"Minor", 0}}},
            {"NetworkAcceptanceVerified", false}, {"LocationChangeSupported", false},
            {"Reason", admitted ? "Native API prerequisites met; HCN determines network acceptance." : "Windows 10 1809 / Server 2019 and required HCN exports must be verified."}};
    }
    inline Json BuildCreate(Json settings, std::string const& explicitLocation, unsigned long build, bool exportsPresent)
    {
        if (explicitLocation != "Local" && explicitLocation != "Remote")
            throw std::invalid_argument("Explicitly choose a local or remote endpoint location.");
        if (!Capability(build, exportsPresent).at("CreateApiAdmitted").get<bool>())
            throw std::invalid_argument("Endpoint creation prerequisites are unavailable or unverified.");
        if (!settings.is_object()) throw std::invalid_argument("Endpoint settings must be an object.");
        for (auto const& item : settings.items())
        {
            auto key = item.key();
            std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if ((key == "flags" && item.key() != "Flags") || (key == "schemaversion" && item.key() != "SchemaVersion"))
                throw std::invalid_argument("Use canonical Flags and SchemaVersion property names.");
        }
        std::uint32_t flags = 0;
        if (!ReadFlags(settings, flags)) throw std::invalid_argument("Endpoint Flags must be unsigned 32-bit integer values.");
        if (explicitLocation == "Local" && (flags & RemoteEndpoint))
            throw std::invalid_argument("RemoteEndpoint in expert settings cannot override the explicit local selection.");
        if (explicitLocation == "Remote")
        {
            if (!settings.contains("SchemaVersion")) settings["SchemaVersion"] = {{"Major", 2}, {"Minor", 0}};
            auto const& schema = settings.at("SchemaVersion");
            if (!schema.is_object() || schema.size() != 2 || !schema.contains("Major") || !schema.contains("Minor") ||
                !schema.at("Major").is_number_integer() || !schema.at("Minor").is_number_integer() ||
                schema.at("Major") != 2 || schema.at("Minor") != 0)
                throw std::invalid_argument("This remote endpoint workflow uses the documented HCN schema 2.0.");
            flags |= RemoteEndpoint;
        }
        settings["Flags"] = flags;
        return settings;
    }
}
