// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox
{
    // HCS Devices.VirtioSerial.Ports (schema 2.2). Description is editor metadata.
    struct VirtioSerialPortConfiguration
    {
        std::uint32_t PortId = 0;
        std::string Name;
        std::string NamedPipe;
        std::string Description;
    };

    inline void ValidateVirtioSerialPorts(std::vector<VirtioSerialPortConfiguration> const& ports)
    {
        // Resource limits are NanaBox editor limits, not HCS port-count claims.
        if (ports.size() > 256) throw std::invalid_argument("NanaBox supports at most 256 configured Virtio serial channels");
        std::set<std::uint32_t> ids;
        std::set<std::string> pipes;
        for (auto const& port : ports)
        {
            if (!ids.insert(port.PortId).second) throw std::invalid_argument("Virtio serial port IDs must be unique");
            auto text = [](std::string const& value, std::size_t limit)
            {
                if (value.size() > limit || value.find('\0') != std::string::npos)
                    throw std::invalid_argument("Invalid Virtio serial channel text");
            };
            text(port.Name, 4096); text(port.NamedPipe, 4096); text(port.Description, 16384);
            // Local host pipe paths only. Do not probe or open a user endpoint.
            auto pipe = port.NamedPipe;
            for (auto& ch : pipe) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
            if (pipe.size() <= 9 || pipe.compare(0, 9, "\\\\.\\pipe\\") != 0)
                throw std::invalid_argument("Virtio serial requires a local host pipe path beginning \\\\.\\pipe\\");
            if (!pipes.insert(pipe).second) throw std::invalid_argument("Virtio serial host pipe paths must be unique");
        }
    }

    inline nlohmann::json FromVirtioSerialPorts(std::vector<VirtioSerialPortConfiguration> const& ports)
    {
        ValidateVirtioSerialPorts(ports);
        auto result = nlohmann::json::array();
        for (auto const& port : ports)
        {
            nlohmann::json item = {{"PortId", port.PortId}, {"Name", port.Name}, {"NamedPipe", port.NamedPipe}};
            if (!port.Description.empty()) item["Description"] = port.Description;
            result.push_back(std::move(item));
        }
        return result;
    }

    inline std::vector<VirtioSerialPortConfiguration> ToVirtioSerialPorts(nlohmann::json const& value)
    {
        if (!value.is_array() || value.size() > 256) throw std::invalid_argument("VirtioSerialPorts must be an array with at most 256 channels");
        std::vector<VirtioSerialPortConfiguration> result;
        for (auto const& item : value)
        {
            if (!item.is_object()) throw std::invalid_argument("Virtio serial channel must be an object");
            for (auto const& [key, field] : item.items())
                if (key != "PortId" && key != "Name" && key != "NamedPipe" && key != "Description")
                    throw std::invalid_argument("Unknown Virtio serial channel property: " + key);
            auto const& id = item.at("PortId");
            if ((!id.is_number_unsigned() && (!id.is_number_integer() || id.get<std::int64_t>() < 0)) ||
                id.get<std::uint64_t>() > (std::numeric_limits<std::uint32_t>::max)())
                throw std::invalid_argument("Virtio serial PortId must be a uint32 integer");
            VirtioSerialPortConfiguration port;
            port.PortId = id.get<std::uint32_t>();
            port.Name = item.value("Name", std::string());
            port.NamedPipe = item.at("NamedPipe").get<std::string>();
            port.Description = item.value("Description", std::string());
            result.push_back(std::move(port));
        }
        ValidateVirtioSerialPorts(result); return result;
    }

    inline nlohmann::json MakeHcsVirtioSerial(std::vector<VirtioSerialPortConfiguration> const& ports)
    {
        ValidateVirtioSerialPorts(ports);
        auto result = nlohmann::json{{"Ports", nlohmann::json::object()}};
        for (auto const& port : ports)
            result["Ports"][std::to_string(port.PortId)] = {{"Name", port.Name}, {"NamedPipe", port.NamedPipe}};
        return result;
    }

    inline bool SameHcsVirtioSerial(std::vector<VirtioSerialPortConfiguration> const& active,
        std::vector<VirtioSerialPortConfiguration> const& desired)
    {
        // Reordering rows or editing local descriptions does not change a device.
        return MakeHcsVirtioSerial(active) == MakeHcsVirtioSerial(desired);
    }
}
