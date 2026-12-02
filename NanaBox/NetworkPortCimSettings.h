#pragma once

#include "NetworkPortSettings.h"
#include <optional>
#include <variant>
#include <vector>
#include <type_traits>

namespace NanaBox
{
    // Preserve the provider's property widths independently of JSON/PowerShell
    // number inference. An absent Properties means remove the feature.
    using NetworkPortCimValue = std::variant<bool, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t>;

    struct NetworkPortCimProperty
    {
        std::string Name;
        NetworkPortCimValue Value;
    };

    struct NetworkPortCimFeature
    {
        std::string Class;
        std::optional<std::vector<NetworkPortCimProperty>> Properties;
    };

    inline std::vector<NetworkPortCimFeature> ToNetworkPortCimSettings(NetworkPortConfiguration const& Value)
    {
        ValidateNetworkPortSettings(Value);
        if (Value.ProtectedNetwork.has_value() || Value.GuestDeviceNaming.has_value())
            throw std::invalid_argument("ProtectedNetwork and GuestDeviceNaming require a VMMS-managed Hyper-V adapter; the owned HCN endpoint backend does not expose these operations");
        std::uint8_t Mirror = Value.PortMirroring == "Source" ? 2 : Value.PortMirroring == "Destination" ? 1 : 0;
        std::vector<NetworkPortCimFeature> Result;
        Result.push_back({"Msvm_EthernetSwitchPortSecuritySettingData", std::vector<NetworkPortCimProperty>{
            {"AllowMacSpoofing", Value.AllowMacSpoofing},
            {"EnableDhcpGuard", !Value.AllowDhcpServer},
            {"EnableRouterGuard", Value.RouterGuard},
            {"MonitorMode", Mirror},
            {"AllowTeaming", Value.AllowTeaming}}});
        Result.push_back({"Msvm_EthernetSwitchPortVlanSettingData", std::nullopt});
        if (Value.VlanId)
            Result.back().Properties = std::vector<NetworkPortCimProperty>{
                {"OperationMode", std::uint32_t{1}}, {"AccessVlanId", static_cast<std::uint16_t>(Value.VlanId)}};
        Result.push_back({"Msvm_EthernetSwitchPortBandwidthSettingData", std::vector<NetworkPortCimProperty>{
            {"Reservation", Value.MinimumBandwidth}, {"Limit", Value.MaximumBandwidth}, {"Weight", std::uint64_t{0}}}});
        Result.push_back({"Msvm_EthernetSwitchPortOffloadSettingData", std::vector<NetworkPortCimProperty>{
            {"VMQOffloadWeight", std::uint32_t{Value.VmqEnabled ? 100u : 0u}},
            {"IPSecOffloadLimit", Value.IpsecOffloadMaximumSecurityAssociation}}});
        return Result;
    }

    inline nlohmann::json FromNetworkPortCimSettings(std::vector<NetworkPortCimFeature> const& Features)
    {
        auto Result = nlohmann::json::array();
        for (auto const& Feature : Features)
        {
            nlohmann::json Properties = nullptr;
            if (Feature.Properties)
            {
                Properties = nlohmann::json::array();
                for (auto const& Property : *Feature.Properties)
                    std::visit([&](auto Value)
                    {
                        using T = decltype(Value);
                        char const* Type = nullptr;
                        if constexpr (std::is_same_v<T, bool>) Type = "Boolean";
                        else if constexpr (std::is_same_v<T, std::uint8_t>) Type = "UInt8";
                        else if constexpr (std::is_same_v<T, std::uint16_t>) Type = "UInt16";
                        else if constexpr (std::is_same_v<T, std::uint32_t>) Type = "UInt32";
                        else if constexpr (std::is_same_v<T, std::uint64_t>) Type = "UInt64";
                        Properties.push_back({{"Name", Property.Name}, {"Type", Type}, {"Value", Value}});
                    }, Property.Value);
            }
            Result.push_back({{"Class", Feature.Class}, {"Properties", Properties}});
        }
        return Result;
    }
}
