// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "NetworkPortCimSettings.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Condition, std::string_view Name)
    {
        ++Checks;
        if (!Condition)
        {
            ++Failures;
            std::cerr << "FAIL " << Name << '\n';
        }
    }

    NanaBox::NetworkPortCimValue const& FindValue(
        std::vector<NanaBox::NetworkPortCimFeature> const& Features,
        std::string_view Class, std::string_view Property)
    {
        for (auto const& Feature : Features)
        {
            if (Feature.Class != Class || !Feature.Properties)
                continue;
            for (auto const& Value : *Feature.Properties)
                if (Value.Name == Property)
                    return Value.Value;
        }
        throw std::runtime_error("Expected CIM property was not emitted");
    }

    std::optional<std::vector<NanaBox::NetworkPortCimProperty>> const& FindFeature(
        std::vector<NanaBox::NetworkPortCimFeature> const& Features, std::string_view Class)
    {
        for (auto const& Feature : Features)
            if (Feature.Class == Class)
                return Feature.Properties;
        throw std::runtime_error("Expected CIM feature was not emitted");
    }

    bool Rejects(NanaBox::NetworkPortConfiguration const& Policy)
    {
        try { (void)NanaBox::ToNetworkPortCimSettings(Policy); }
        catch (std::invalid_argument const&) { return true; }
        return false;
    }
}

int main()
{
    using namespace NanaBox;
    constexpr std::string_view Security = "Msvm_EthernetSwitchPortSecuritySettingData";
    constexpr std::string_view Vlan = "Msvm_EthernetSwitchPortVlanSettingData";
    constexpr std::string_view Bandwidth = "Msvm_EthernetSwitchPortBandwidthSettingData";
    constexpr auto CimMax = static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)());

    NetworkPortConfiguration Policy;
    Policy.AllowDhcpServer = true;
    auto Features = ToNetworkPortCimSettings(Policy);
    auto const& DhcpDisabled = FindValue(Features, Security, "EnableDhcpGuard");
    Check(std::holds_alternative<bool>(DhcpDisabled) && !std::get<bool>(DhcpDisabled),
        "DHCP server allowed maps to DHCP guard disabled");

    Policy.AllowDhcpServer = false;
    Features = ToNetworkPortCimSettings(Policy);
    auto const& DhcpEnabled = FindValue(Features, Security, "EnableDhcpGuard");
    Check(std::holds_alternative<bool>(DhcpEnabled) && std::get<bool>(DhcpEnabled),
        "DHCP server denied maps to DHCP guard enabled");

    struct MirrorCase { char const* Name; std::uint8_t Cim; };
    for (auto const Test : {MirrorCase{"None", 0}, MirrorCase{"Destination", 1}, MirrorCase{"Source", 2}})
    {
        Policy.PortMirroring = Test.Name;
        Features = ToNetworkPortCimSettings(Policy);
        auto const& Value = FindValue(Features, Security, "MonitorMode");
        Check(std::holds_alternative<std::uint8_t>(Value) && std::get<std::uint8_t>(Value) == Test.Cim,
            "port mirroring enum conversion");
    }

    Policy.VlanId = 4094;
    Features = ToNetworkPortCimSettings(Policy);
    auto const& BoundaryVlan = FindValue(Features, Vlan, "AccessVlanId");
    Check(std::holds_alternative<std::uint16_t>(BoundaryVlan) && std::get<std::uint16_t>(BoundaryVlan) == 4094,
        "maximum valid VLAN ID retained");

    Policy.VlanId = 0;
    Features = ToNetworkPortCimSettings(Policy);
    Check(!FindFeature(Features, Vlan), "VLAN zero removes CIM feature");

    Policy.MinimumBandwidth = CimMax;
    Policy.MaximumBandwidth = CimMax;
    Features = ToNetworkPortCimSettings(Policy);
    auto const& MaximumReservation = FindValue(Features, Bandwidth, "Reservation");
    auto const& MaximumLimit = FindValue(Features, Bandwidth, "Limit");
    Check(std::holds_alternative<std::uint64_t>(MaximumReservation) && std::get<std::uint64_t>(MaximumReservation) == CimMax,
        "INT64_MAX reservation remains UInt64 without truncation");
    Check(std::holds_alternative<std::uint64_t>(MaximumLimit) && std::get<std::uint64_t>(MaximumLimit) == CimMax,
        "INT64_MAX limit remains UInt64 without truncation");
    auto Serialized = FromNetworkPortCimSettings(Features);
    Check(Serialized[2]["Properties"][0]["Type"] == "UInt64" &&
        Serialized[2]["Properties"][0]["Value"].get<std::uint64_t>() == CimMax,
        "serialized upper-bound bandwidth stays UInt64");

    auto AboveCimMax = CimMax + 1;
    Policy.MinimumBandwidth = 0;
    Policy.MaximumBandwidth = AboveCimMax;
    Check(Rejects(Policy), "bandwidth above CIM signed bound rejected");
    Policy.MinimumBandwidth = AboveCimMax;
    Policy.MaximumBandwidth = 0;
    Check(Rejects(Policy), "minimum bandwidth above CIM signed bound rejected");
    Policy.MinimumBandwidth = (std::numeric_limits<std::uint64_t>::max)();
    Check(Rejects(Policy), "UINT64_MAX bandwidth rejected without wraparound");
    Policy.MinimumBandwidth = 2;
    Policy.MaximumBandwidth = 1;
    Check(Rejects(Policy), "minimum greater than nonzero maximum rejected");

    Policy.MinimumBandwidth = 0;
    Policy.MaximumBandwidth = 0;
    Policy.VlanId = 4095;
    Check(Rejects(Policy), "VLAN ID above 4094 rejected");

    std::cout << Checks << " checks; " << Failures << " failures.\n";
    return Failures ? 1 : 0;
}
