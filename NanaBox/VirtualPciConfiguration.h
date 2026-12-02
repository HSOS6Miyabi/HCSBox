// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox
{
    struct VirtualPciFunctionConfiguration
    {
        std::string DeviceInstancePath;
        std::uint16_t VirtualFunction = 0;
        std::optional<bool> AllowDirectTranslatedP2P;
    };
    struct VirtualPciDeviceConfiguration
    {
        std::vector<VirtualPciFunctionConfiguration> Functions;
        std::optional<bool> PropagateNumaAffinity;
    };
    struct VirtualPciConfiguration
    {
        bool Configured = false;
        std::map<std::string, VirtualPciDeviceConfiguration> Devices;
    };
    inline std::string VirtualPciFold(std::string text)
    {
        for (auto& ch : text) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
        return text;
    }
    inline void VirtualPciText(std::string const& value, char const* field)
    {
        // NanaBox input limits; these are not claimed HCS resource limits.
        if (value.empty() || value.size() > 32767 || value.find('\0') != value.npos)
            throw std::invalid_argument(std::string("Invalid VirtualPci ") + field);
        for (unsigned char ch : value) if (ch < 32 || ch == 127)
            throw std::invalid_argument(std::string("Control character in VirtualPci ") + field);
    }
    inline void ValidateVirtualPciId(std::string const& id)
    {
        VirtualPciText(id, "instance ID");
        if (id == "." || id == ".." || id.find_first_of("/\\%?#") != id.npos)
            throw std::invalid_argument("VirtualPci instance ID must be a single resource path segment");
    }
    inline std::uint32_t ValidateVirtualPci(VirtualPciConfiguration const& value)
    {
        if (!value.Configured && !value.Devices.empty())
            throw std::invalid_argument("VirtualPci devices require Configured=true");
        std::uint32_t minor = value.Configured ? 3u : 0u;
        std::set<std::string> ids;
        std::set<std::pair<std::string, std::uint16_t>> functions;
        if (value.Devices.size() > 256) throw std::invalid_argument("NanaBox supports at most 256 VirtualPci instances");
        for (auto const& [id, device] : value.Devices)
        {
            ValidateVirtualPciId(id);
            if (!ids.insert(VirtualPciFold(id)).second) throw std::invalid_argument("Duplicate VirtualPci instance ID");
            if (device.Functions.empty() || device.Functions.size() > 256)
                throw std::invalid_argument("A VirtualPci instance needs 1–256 configured functions");
            if (device.PropagateNumaAffinity) minor = 11;
            for (auto const& function : device.Functions)
            {
                VirtualPciText(function.DeviceInstancePath, "DeviceInstancePath");
                if (!functions.emplace(VirtualPciFold(function.DeviceInstancePath), function.VirtualFunction).second)
                    throw std::invalid_argument("A physical device function cannot appear in multiple VirtualPci rows");
                if (function.AllowDirectTranslatedP2P && minor < 4) minor = 4;
            }
        }
        return minor;
    }
    inline void VirtualPciKnownFields(nlohmann::json const& value, std::initializer_list<char const*> fields)
    {
        if (!value.is_object()) throw std::invalid_argument("VirtualPci entry must be an object");
        for (auto const& entry : value.items())
        {
            bool known = false;
            for (auto field : fields) if (entry.key() == field) known = true;
            if (!known) throw std::invalid_argument("Unknown VirtualPci field: " + entry.key());
        }
    }
    inline nlohmann::json MakeHcsVirtualPciDevice(VirtualPciDeviceConfiguration const& value)
    {
        VirtualPciConfiguration check; check.Configured = true; check.Devices.emplace("validation", value);
        (void)ValidateVirtualPci(check);
        auto result = nlohmann::json{{"Functions", nlohmann::json::array()}};
        if (value.PropagateNumaAffinity) result["PropagateNumaAffinity"] = *value.PropagateNumaAffinity;
        for (auto const& function : value.Functions)
        {
            auto item = nlohmann::json{{"DeviceInstancePath", function.DeviceInstancePath}, {"VirtualFunction", function.VirtualFunction}};
            if (function.AllowDirectTranslatedP2P) item["AllowDirectTranslatedP2P"] = *function.AllowDirectTranslatedP2P;
            result["Functions"].push_back(std::move(item));
        }
        return result;
    }
    inline nlohmann::json FromVirtualPciConfiguration(VirtualPciConfiguration const& value)
    {
        (void)ValidateVirtualPci(value);
        auto result = nlohmann::json::object();
        for (auto const& [id, device] : value.Devices) result[id] = MakeHcsVirtualPciDevice(device);
        return result;
    }
    inline void AppendHcsVirtualPci(nlohmann::json& devices, VirtualPciConfiguration const& value)
    {
        if (!devices.is_object()) throw std::invalid_argument("HCS Devices must be an object before VirtualPci assembly");
        (void)ValidateVirtualPci(value);
        if (value.Configured) devices["VirtualPci"] = FromVirtualPciConfiguration(value);
    }
    inline VirtualPciConfiguration ToVirtualPciConfiguration(nlohmann::json const& value)
    {
        if (!value.is_object()) throw std::invalid_argument("VirtualPci must be an instance ID map");
        VirtualPciConfiguration result; result.Configured = true;
        for (auto const& [id, item] : value.items())
        {
            VirtualPciKnownFields(item, {"Functions", "PropagateNumaAffinity"});
            VirtualPciDeviceConfiguration device;
            if (item.contains("PropagateNumaAffinity")) device.PropagateNumaAffinity = item.at("PropagateNumaAffinity").get<bool>();
            auto const& functions = item.at("Functions");
            if (!functions.is_array()) throw std::invalid_argument("VirtualPci Functions must be an array");
            for (auto const& entry : functions)
            {
                VirtualPciKnownFields(entry, {"DeviceInstancePath", "VirtualFunction", "AllowDirectTranslatedP2P"});
                VirtualPciFunctionConfiguration function;
                function.DeviceInstancePath = entry.at("DeviceInstancePath").get<std::string>();
                if (entry.contains("VirtualFunction"))
                {
                    auto const& number = entry.at("VirtualFunction");
                    if (!number.is_number_integer() || (!number.is_number_unsigned() && number.get<std::int64_t>() < 0) || number.get<std::uint64_t>() > UINT16_MAX)
                        throw std::invalid_argument("VirtualPci VirtualFunction must be a uint16 integer");
                    function.VirtualFunction = number.get<std::uint16_t>();
                }
                if (entry.contains("AllowDirectTranslatedP2P")) function.AllowDirectTranslatedP2P = entry.at("AllowDirectTranslatedP2P").get<bool>();
                device.Functions.push_back(std::move(function));
            }
            result.Devices.emplace(id, std::move(device));
        }
        (void)ValidateVirtualPci(result); return result;
    }
    inline void RejectVirtualPciExpertSettings(std::string const& text)
    {
        if (text.empty()) return;
        if (text.size() > 1024 * 1024) throw std::invalid_argument("Additional HCS settings exceed 1 MiB");
        auto value = nlohmann::json::parse(text);
        if (!value.is_object()) throw std::invalid_argument("Additional HCS settings must be an object");
        for (auto const& entry : value.items())
            if (VirtualPciFold(entry.key()) == "devices")
            {
                // A scalar/null Devices replacement can erase typed ownership.
                if (!entry.value().is_object()) throw std::invalid_argument("Additional HCS Devices must be an object");
                for (auto const& device : entry.value().items())
                    if (VirtualPciFold(device.key()) == "virtualpci")
                        throw std::invalid_argument("Configure VirtualPci through the typed PCI editor; raw overrides bypass device admission");
            }
    }
}
