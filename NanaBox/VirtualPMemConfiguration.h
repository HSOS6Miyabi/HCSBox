// Base: f360bff016775a7577dec87219a3fe723778a087
// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <map>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace NanaBox
{
    enum class VirtualPMemImageFormat { Vhdx, Vhd1 };
    enum class VirtualPMemBacking { Virtual, Physical };
    struct VirtualPMemMappingConfiguration
    {
        std::string HostPath;
        VirtualPMemImageFormat ImageFormat = VirtualPMemImageFormat::Vhdx;
    };
    struct VirtualPMemDeviceConfiguration
    {
        std::string HostPath;
        bool ReadOnly = false;
        VirtualPMemImageFormat ImageFormat = VirtualPMemImageFormat::Vhdx;
        std::optional<std::uint64_t> SizeBytes;
        std::map<std::uint64_t, VirtualPMemMappingConfiguration> Mappings;
    };
    struct VirtualPMemConfiguration
    {
        bool Configured = false;
        std::optional<std::uint8_t> MaximumCount;
        std::optional<std::uint64_t> MaximumSizeBytes;
        std::optional<VirtualPMemBacking> Backing;
        std::map<std::uint8_t, VirtualPMemDeviceConfiguration> Devices;
    };
    inline std::uint64_t VirtualPMemUnsigned(nlohmann::json const& value)
    {
        if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
            throw std::invalid_argument("VirtualPMem values must be unsigned integers");
        return value.get<std::uint64_t>();
    }
    inline std::uint64_t VirtualPMemMapKey(std::string const& key)
    {
        if (key.empty() || (key.size() > 1 && key.front() == '0'))
            throw std::invalid_argument("VirtualPMem IDs and offsets must use canonical decimal notation");
        std::uint64_t value = 0;
        for (auto ch : key)
        {
            if (ch < '0' || ch > '9' || value > (UINT64_MAX - static_cast<unsigned>(ch - '0')) / 10)
                throw std::invalid_argument("VirtualPMem ID or offset exceeds uint64");
            value = value * 10 + static_cast<unsigned>(ch - '0');
        }
        return value;
    }
    inline void VirtualPMemKnownFields(nlohmann::json const& object, std::initializer_list<char const*> fields)
    {
        if (!object.is_object()) throw std::invalid_argument("VirtualPMem configuration must be an object");
        for (auto const& entry : object.items())
        {
            bool known = false;
            for (auto field : fields) if (entry.key() == field) known = true;
            if (!known) throw std::invalid_argument("Unknown VirtualPMem field: " + entry.key());
        }
    }
    inline char const* VirtualPMemFormatName(VirtualPMemImageFormat value)
    {
        switch (value)
        {
        case VirtualPMemImageFormat::Vhdx: return "Vhdx";
        case VirtualPMemImageFormat::Vhd1: return "Vhd1";
        default: throw std::invalid_argument("Invalid VirtualPMem image format");
        }
    }
    inline VirtualPMemImageFormat ParseVirtualPMemFormat(nlohmann::json const& value)
    {
        if (value == "Vhdx") return VirtualPMemImageFormat::Vhdx;
        if (value == "Vhd1") return VirtualPMemImageFormat::Vhd1;
        throw std::invalid_argument("VirtualPMem ImageFormat must be Vhdx or Vhd1");
    }
    inline std::uint32_t ValidateVirtualPMem(VirtualPMemConfiguration const& value)
    {
        std::uint32_t minor = 0;
        if (value.Backing)
        {
            if (*value.Backing != VirtualPMemBacking::Virtual && *value.Backing != VirtualPMemBacking::Physical)
                throw std::invalid_argument("Invalid VirtualPMem backing type");
            minor = 1;
        }
        for (auto const& [id, device] : value.Devices)
        {
            (void)id; (void)VirtualPMemFormatName(device.ImageFormat);
            if (!device.HostPath.empty() && !device.Mappings.empty())
                throw std::invalid_argument("VirtualPMem HostPath and Mappings are alternative backing sources");
            if (device.SizeBytes || !device.Mappings.empty()) minor = 2;
            for (auto const& [offset, mapping] : device.Mappings)
            {
                if (mapping.HostPath.empty()) throw std::invalid_argument("VirtualPMem mapping HostPath is required");
                (void)VirtualPMemFormatName(mapping.ImageFormat);
                if (device.SizeBytes && *device.SizeBytes && offset >= *device.SizeBytes)
                    throw std::invalid_argument("VirtualPMem mapping offset must be below the device size");
            }
        }
        return minor;
    }
    inline nlohmann::json FromVirtualPMemConfiguration(VirtualPMemConfiguration const& value)
    {
        (void)ValidateVirtualPMem(value);
        auto result = nlohmann::json::object();
        if (value.MaximumCount) result["MaximumCount"] = *value.MaximumCount;
        if (value.MaximumSizeBytes) result["MaximumSizeBytes"] = *value.MaximumSizeBytes;
        if (value.Backing) result["Backing"] = *value.Backing == VirtualPMemBacking::Virtual ? "Virtual" : "Physical";
        result["Devices"] = nlohmann::json::object();
        for (auto const& [id, device] : value.Devices)
        {
            auto item = nlohmann::json{{"ReadOnly", device.ReadOnly}, {"ImageFormat", VirtualPMemFormatName(device.ImageFormat)}};
            if (!device.HostPath.empty()) item["HostPath"] = device.HostPath;
            if (device.SizeBytes) item["SizeBytes"] = *device.SizeBytes;
            for (auto const& [offset, mapping] : device.Mappings)
                item["Mappings"][std::to_string(offset)] = {{"HostPath", mapping.HostPath}, {"ImageFormat", VirtualPMemFormatName(mapping.ImageFormat)}};
            result["Devices"][std::to_string(id)] = std::move(item);
        }
        return result;
    }
    inline VirtualPMemConfiguration ToVirtualPMemConfiguration(nlohmann::json const& object)
    {
        VirtualPMemKnownFields(object, {"MaximumCount", "MaximumSizeBytes", "Backing", "Devices"});
        VirtualPMemConfiguration result; result.Configured = true;
        if (object.contains("MaximumCount"))
        {
            auto count = VirtualPMemUnsigned(object.at("MaximumCount"));
            if (count > UINT8_MAX) throw std::invalid_argument("VirtualPMem MaximumCount exceeds uint8");
            result.MaximumCount = static_cast<std::uint8_t>(count);
        }
        if (object.contains("MaximumSizeBytes")) result.MaximumSizeBytes = VirtualPMemUnsigned(object.at("MaximumSizeBytes"));
        if (object.contains("Backing"))
        {
            auto const& backing = object.at("Backing");
            if (backing == "Virtual") result.Backing = VirtualPMemBacking::Virtual;
            else if (backing == "Physical") result.Backing = VirtualPMemBacking::Physical;
            else throw std::invalid_argument("VirtualPMem Backing must be Virtual or Physical");
        }
        if (object.contains("Devices"))
        {
            auto const& devices = object.at("Devices");
            if (!devices.is_object()) throw std::invalid_argument("VirtualPMem Devices must be an ID map");
            for (auto const& [key, item] : devices.items())
            {
                auto id = VirtualPMemMapKey(key);
                if (id > UINT8_MAX) throw std::invalid_argument("VirtualPMem device ID exceeds uint8");
                VirtualPMemKnownFields(item, {"HostPath", "ReadOnly", "ImageFormat", "SizeBytes", "Mappings"});
                VirtualPMemDeviceConfiguration device;
                if (item.contains("HostPath")) device.HostPath = item.at("HostPath").get<std::string>();
                if (item.contains("ReadOnly")) device.ReadOnly = item.at("ReadOnly").get<bool>();
                if (item.contains("ImageFormat")) device.ImageFormat = ParseVirtualPMemFormat(item.at("ImageFormat"));
                if (item.contains("SizeBytes")) device.SizeBytes = VirtualPMemUnsigned(item.at("SizeBytes"));
                if (item.contains("Mappings"))
                {
                    auto const& mappings = item.at("Mappings");
                    if (!mappings.is_object()) throw std::invalid_argument("VirtualPMem Mappings must be an offset map");
                    for (auto const& [offset, mapping] : mappings.items())
                    {
                        VirtualPMemKnownFields(mapping, {"HostPath", "ImageFormat"});
                        VirtualPMemMappingConfiguration parsed;
                        parsed.HostPath = mapping.at("HostPath").get<std::string>();
                        if (mapping.contains("ImageFormat")) parsed.ImageFormat = ParseVirtualPMemFormat(mapping.at("ImageFormat"));
                        device.Mappings.emplace(VirtualPMemMapKey(offset), std::move(parsed));
                    }
                }
                result.Devices.emplace(static_cast<std::uint8_t>(id), std::move(device));
            }
        }
        (void)ValidateVirtualPMem(result); return result;
    }
}
