// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciPreflight.h"
#include "HostCompute.h"
#include <algorithm>

namespace NanaBox
{
    struct VirtualPciHostOperations
    {
        std::function<nlohmann::json(std::vector<std::string> const&)> QueryAssignable;
        std::function<nlohmann::json()> QueryHcsBasic;
    };
    inline VirtualPciHostOperations NativeVirtualPciHostOperations()
    {
        return {[](std::vector<std::string> const& paths)
            { return nlohmann::json::parse(QueryVirtualPciHostAssignableDevices(paths)); },
            []() { return nlohmann::json::parse(winrt::to_string(HcsGetServiceProperties(L"{\"PropertyTypes\":[\"Basic\"]}"))); }};
    }
    inline std::uint32_t VirtualPciHostSchemaMinor(nlohmann::json const& basic)
    {
        std::uint32_t maximum = 0;
        auto const& properties = basic.at("Properties");
        if (!properties.is_array() || properties.size() > 256) throw std::invalid_argument("Invalid HCS Basic properties");
        for (auto const& property : properties)
        {
            if (!property.contains("SupportedSchemaVersions")) continue;
            auto const& versions = property.at("SupportedSchemaVersions");
            if (!versions.is_array() || versions.size() > 256) throw std::invalid_argument("Invalid HCS supported schemas");
            for (auto const& version : versions)
            {
                auto const& major = version.at("Major"); auto const& minor = version.at("Minor");
                if (!major.is_number_integer() || !minor.is_number_integer() ||
                    (!major.is_number_unsigned() && major.get<std::int64_t>() < 0) ||
                    (!minor.is_number_unsigned() && minor.get<std::int64_t>() < 0) || minor.get<std::uint64_t>() > 65535)
                    throw std::invalid_argument("Invalid HCS supported schema version");
                if (major.get<std::uint64_t>() == 2 && minor.get<std::uint32_t>() > maximum) maximum = minor.get<std::uint32_t>();
            }
        }
        return maximum;
    }
    class VirtualPciPreparedDevices
    {
        VirtualPciConfiguration Original;
        VirtualPciHostOperations Operations;
        std::vector<std::string> Paths;
        nlohmann::json Observation;
        std::uint32_t RequiredMinor = 0;
        nlohmann::json Query() const
        {
            auto maximum = VirtualPciHostSchemaMinor(Operations.QueryHcsBasic());
            if (maximum < RequiredMinor)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"The host does not report the required Virtual PCI HCS schema.");
            auto observation = Operations.QueryAssignable(Paths);
            if (!observation.is_object() || observation.value("Provider", std::string()) != "Hyper-V.Get-VMHostAssignableDevice" ||
                !observation.contains("Items") || !observation.at("Items").is_array() || observation.at("Items").size() != Paths.size())
                throw std::invalid_argument("Invalid native Virtual PCI assignable-device observation");
            std::set<std::string> returned;
            for (auto const& item : observation.at("Items"))
            {
                auto path = item.at("InstancePath").get<std::string>();
                auto const& count = item.at("MatchCount");
                if (!returned.insert(VirtualPciFold(path)).second ||
                    std::find(Paths.begin(), Paths.end(), path) == Paths.end() ||
                    !count.is_number_integer() || count != 1 || item.at("ResultType") != "Microsoft.HyperV.PowerShell.VMHostAssignableDevice")
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY), L"A configured PCI device is not uniquely available in the native host assignable-device catalogue. Prepare it externally using the supported host workflow.");
            }
            return observation;
        }
    public:
        explicit VirtualPciPreparedDevices(VirtualPciConfiguration const& value, std::uint32_t documentMinor,
            VirtualPciHostOperations operations = NativeVirtualPciHostOperations())
            : Original(value), Operations(std::move(operations))
        {
            RequiredMinor = (std::max)(documentMinor, ValidateVirtualPci(value));
            if (value.Devices.empty()) return;
            if (!Operations.QueryAssignable || !Operations.QueryHcsBasic) throw std::invalid_argument("Virtual PCI native admission provider is incomplete");
            std::set<std::string> unique;
            for (auto const& [id, device] : value.Devices)
            {
                (void)id;
                for (auto const& function : device.Functions)
                {
                    // Get-VMHostAssignableDevice's documented InstancePath filter
                    // consumes the host PnP instance path, never a guessed location.
                    auto path = function.DeviceInstancePath;
                    if (path.find('\\') == path.npos || path.compare(0, 4, "\\\\?\\") == 0)
                        throw std::invalid_argument("Native Virtual PCI admission requires a host PnP instance path, not an interface or location path");
                    if (unique.insert(VirtualPciFold(path)).second) Paths.push_back(std::move(path));
                }
            }
            Observation = Query();
        }
        void Verify(VirtualPciConfiguration const& current) const
        {
            if (current.Configured != Original.Configured || FromVirtualPciConfiguration(current) != FromVirtualPciConfiguration(Original))
                throw std::invalid_argument("Virtual PCI configuration changed after native admission");
            if (!Paths.empty() && Query() != Observation)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Virtual PCI assignable-device observation changed before dispatch.");
        }
        nlohmann::json Ledger() const
        {
            return {{"Operation", "NativeReadOnlyAdmission"}, {"Disposition", Paths.empty() ? "NoDevices" : "EligibleForHcsValidation"},
                {"HostDevicePreparedByNanaBox", false}, {"HostDeviceMutated", false}, {"RequiredSchemaMinor", RequiredMinor}, {"Observation", Observation}};
        }
    };
}
