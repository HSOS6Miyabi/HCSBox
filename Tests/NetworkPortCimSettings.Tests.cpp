// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "NetworkPortCimSettings.h"

#include <algorithm>
#include <iostream>
#include <ranges>
#include <stdexcept>
#include <string_view>

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Value, std::string_view Name)
    {
        ++Checks;
        if (!Value) { ++Failures; std::cerr << "FAIL " << Name << '\n'; }
    }

    NanaBox::NetworkPortCimFeature const& Feature(std::vector<NanaBox::NetworkPortCimFeature> const& Features, std::string_view Class)
    {
        auto Found = std::ranges::find_if(Features, [&](auto const& Value) { return Value.Class == Class; });
        if (Found == Features.end()) throw std::runtime_error("missing CIM feature");
        return *Found;
    }

    NanaBox::NetworkPortCimProperty const& Property(NanaBox::NetworkPortCimFeature const& Feature, std::string_view Name)
    {
        if (!Feature.Properties) throw std::runtime_error("removed CIM feature has no properties");
        auto Found = std::ranges::find_if(*Feature.Properties, [&](auto const& Value) { return Value.Name == Name; });
        if (Found == Feature.Properties->end()) throw std::runtime_error("missing CIM property");
        return *Found;
    }

    template<typename T>
    void Has(NanaBox::NetworkPortCimFeature const& Feature, std::string_view Name, T Expected, std::string_view CheckName)
    {
        auto const& Value = Property(Feature, Name).Value;
        Check(std::holds_alternative<T>(Value) && std::get<T>(Value) == Expected, CheckName);
    }
}

int main()
{
    using namespace NanaBox;
    NetworkPortConfiguration Policy;
    Policy.AllowMacSpoofing = true;
    Policy.AllowDhcpServer = false;
    Policy.RouterGuard = true;
    Policy.VlanId = 4094;
    Policy.MinimumBandwidth = 1'234'567;
    Policy.MaximumBandwidth = 9'876'543;
    Policy.PortMirroring = "Source";
    Policy.AllowTeaming = true;
    Policy.VmqEnabled = false;
    Policy.IpsecOffloadMaximumSecurityAssociation = 4096;
    auto Features = ToNetworkPortCimSettings(Policy);
    Check(Features.size() == 4, "four feature classes emitted");

    auto const& Security = Feature(Features, "Msvm_EthernetSwitchPortSecuritySettingData");
    Has(Security, "AllowMacSpoofing", true, "MAC spoofing Boolean");
    Has(Security, "EnableDhcpGuard", true, "DHCP guard inverse mapping");
    Has(Security, "EnableRouterGuard", true, "router guard Boolean");
    Has(Security, "MonitorMode", std::uint8_t{2}, "source mirror UInt8");
    Has(Security, "AllowTeaming", true, "teaming Boolean");

    auto const& Vlan = Feature(Features, "Msvm_EthernetSwitchPortVlanSettingData");
    Has(Vlan, "OperationMode", std::uint32_t{1}, "VLAN operation mode UInt32");
    Has(Vlan, "AccessVlanId", std::uint16_t{4094}, "VLAN access ID UInt16");

    auto const& Bandwidth = Feature(Features, "Msvm_EthernetSwitchPortBandwidthSettingData");
    Has(Bandwidth, "Reservation", std::uint64_t{1'234'567}, "minimum bandwidth UInt64");
    Has(Bandwidth, "Limit", std::uint64_t{9'876'543}, "maximum bandwidth UInt64");
    Has(Bandwidth, "Weight", std::uint64_t{0}, "bandwidth weight UInt64");

    auto const& Offload = Feature(Features, "Msvm_EthernetSwitchPortOffloadSettingData");
    Has(Offload, "VMQOffloadWeight", std::uint32_t{0}, "disabled VMQ UInt32");
    Has(Offload, "IPSecOffloadLimit", std::uint32_t{4096}, "IPsec limit UInt32");

    auto Serialized = FromNetworkPortCimSettings(Features);
    Check(Serialized.size() == 4 && Serialized[0]["Properties"][3]["Type"] == "UInt8" &&
        Serialized[2]["Properties"][0]["Type"] == "UInt64" && Serialized[3]["Properties"][1]["Type"] == "UInt32",
        "serialized provider property types retained");

    Policy.PortMirroring = "Destination";
    Policy.VlanId = 0;
    Policy.VmqEnabled = true;
    Policy.IpsecOffloadMaximumSecurityAssociation = 0;
    Features = ToNetworkPortCimSettings(Policy);
    Has(Feature(Features, "Msvm_EthernetSwitchPortSecuritySettingData"), "MonitorMode", std::uint8_t{1}, "destination mirror UInt8");
    Check(!Feature(Features, "Msvm_EthernetSwitchPortVlanSettingData").Properties, "untagged VLAN removes feature");
    Has(Feature(Features, "Msvm_EthernetSwitchPortOffloadSettingData"), "VMQOffloadWeight", std::uint32_t{100}, "enabled VMQ UInt32");
    Has(Feature(Features, "Msvm_EthernetSwitchPortOffloadSettingData"), "IPSecOffloadLimit", std::uint32_t{0}, "zero disables IPsec offload");

    Policy.PortMirroring = "None";
    Features = ToNetworkPortCimSettings(Policy);
    Has(Feature(Features, "Msvm_EthernetSwitchPortSecuritySettingData"), "MonitorMode", std::uint8_t{0}, "disabled mirror UInt8");

    Policy.PortMirroring = "invalid";
    bool Rejected = false;
    try { (void)ToNetworkPortCimSettings(Policy); } catch (std::invalid_argument const&) { Rejected = true; }
    Check(Rejected, "invalid mode rejected before CIM conversion");

    std::cout << Checks << " checks; " << Failures << " failures.\n";
    return Failures ? 1 : 0;
}
