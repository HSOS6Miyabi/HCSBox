// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <initializer_list>
#include <utility>
#include <string>
#include <vector>

namespace NanaBox::HcsLayers::VmReferences
{
inline std::string Lower(std::string value)
{ for (auto& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return value; }
struct Reference
{
    std::string Key, Text;
    bool VirtualDisk = false;
};
inline bool PathKey(std::string const& key)
{
    auto name = Lower(key);
    return name.find("path") != name.npos || name.find("file") != name.npos || name.find("directory") != name.npos ||
        name.find("source") != name.npos || name.find("target") != name.npos || name.find("root") != name.npos;
}
inline bool Suffix(std::vector<std::string> const& path, std::initializer_list<char const*> suffix)
{
    if (path.size() < suffix.size()) return false;
    return std::equal(suffix.begin(), suffix.end(), path.end() - suffix.size(),
        [](char const* a, std::string const& b) { return b == a; });
}
inline bool HardwareReference(std::vector<std::string> const& path, bool virtualPciModification)
{
    // Native VirtualMachine.Devices.VirtualPci.<id>.Functions[] and the
    // equivalent typed VirtualPci.Devices.<id>.Functions[] configuration.
    bool pci = (path.size() == 7 && path[0] == "virtualmachine" && path[1] == "devices" && path[2] == "virtualpci") ||
        (path.size() == 5 && path[0] == "virtualpci") ||
        (virtualPciModification && path.size() == 4 && path[0] == "settings");
    if (pci && Suffix(path, {"functions", "*", "deviceinstancepath"})) return true;
    // Typed GPU selections are interface identities. Native AssignmentRequest
    // stores those identities as map KEYS with numeric values, not file paths.
    return (path.size() == 3 && Suffix(path, {"gpu", "selecteddevices", "*"})) ||
        (path.size() == 4 && Suffix(path, {"gpu", "selecteddevices", "*", "deviceinterface"}));
}
inline bool VirtualPciResource(std::string value)
{
    value = Lower(std::move(value));
    constexpr char prefix[] = "virtualmachine/devices/virtualpci/";
    if (value.rfind(prefix, 0) != 0) return false;
    auto id = value.substr(sizeof(prefix) - 1);
    return !id.empty() && id.find('/') == id.npos;
}
// The production visitor emits filesystem candidates into an injected effect.
// It has no Windows, filesystem, device, Store or HCS dependency. A skipped
// hardware identity never reaches URL expansion, Path/PinChain or disk opens.
template<class Json, class Emit>
void Visit(Json const& document, Emit&& emit)
{
    std::size_t count = 0;
    bool pciModification = false;
    if (document.is_object()) for (auto const& [key, item] : document.items())
        if (Lower(key) == "resourcepath" && item.is_string()) pciModification = VirtualPciResource(item.template get<std::string>());
    auto walk = [&](auto&& self, Json const& value, std::vector<std::string> path, bool diskObject, unsigned depth) -> void
    {
        if (depth > 64 || ++count > 131072) throw std::invalid_argument("VM reference document exceeds its bounds.");
        if (value.is_object())
        {
            bool disk = diskObject || (!path.empty() && (path.back() == "virtualdisk" || path.back() == "virtualdisks"));
            for (auto const& [key, item] : value.items())
                if ((Lower(key) == "type" || Lower(key) == "imageformat" || Lower(key) == "format") && item.is_string())
                {
                    auto type = Lower(item.template get<std::string>());
                    disk = disk || type == "virtualdisk" || type == "vhd" || type == "vhd1" || type == "vhdx";
                }
            for (auto const& [key, child] : value.items())
            { auto childPath = path; childPath.push_back(Lower(key)); self(self, child, std::move(childPath), disk, depth + 1); }
        }
        else if (value.is_array()) for (auto const& child : value)
        { auto childPath = path; childPath.push_back("*"); self(self, child, std::move(childPath), diskObject, depth + 1); }
        else if (value.is_string())
        {
            if (HardwareReference(path, pciModification && !path.empty() && path.front() == "settings")) return;
            auto key = path.empty() ? std::string() : path.back();
            // ResourcePath is an HCS address only at the modification envelope,
            // not a global exemption for an arbitrary nested storage property.
            if (path.size() == 1 && (key == "resourcepath" || key == "resourcetype")) return;
            auto text = value.template get<std::string>(); if (text.empty()) return;
            if (text.find('\0') != text.npos) throw std::invalid_argument("Embedded NUL in VM reference.");
            auto lower = Lower(text);
            bool absolute = (text.size() > 2 && text[1] == ':') || text.front() == '\\';
            bool diskSuffix = lower.ends_with(".vhd") || lower.ends_with(".vhdx") || lower.ends_with(".avhd") || lower.ends_with(".avhdx");
            if (absolute || PathKey(key) || diskSuffix || text.find('%') != text.npos || lower.rfind("file:", 0) == 0)
                emit(Reference{key, std::move(text), diskObject});
        }
    };
    walk(walk, document, {}, false, 0);
}
} // namespace NanaBox::HcsLayers::VmReferences
