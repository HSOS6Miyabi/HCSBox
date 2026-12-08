// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace NanaBox::VmmsNicState
{
    using Json = nlohmann::json;
    struct State
    {
        bool Valid = false, FeaturesAvailable = false, GuardAvailable = false, MacAvailable = false, VlanAvailable = false;
        std::string VMId, Id, Revision, MacAddress, VlanMode;
        std::optional<bool> ProtectedNetwork, GuestDeviceNaming, DhcpGuard, RouterGuard, Spoofing, DynamicMac;
        std::optional<unsigned> VlanId;
        bool BandwidthAvailable = false, MirroringAvailable = false, TeamingAvailable = false;
        bool VmqAvailable = false, IpsecAvailable = false;
        std::optional<std::int64_t> MinimumBandwidth, MaximumBandwidth;
        std::optional<std::string> PortMirroring;
        std::optional<bool> AllowTeaming;
        std::optional<std::uint32_t> VmqWeight, IpsecOffloadMaximumSecurityAssociation;
    };
    inline bool Revision(std::string const& value)
    { if (value.size() != 64) return false; for (auto c : value) if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return false; return true; }
    inline std::optional<bool> Boolean(Json const& object, char const* key)
    { if (!object.is_object() || !object.contains(key) || !object.at(key).is_boolean()) return {}; return object.at(key).get<bool>(); }
    inline std::optional<std::int64_t> Bandwidth(std::string_view text)
    {
        if (text.empty() || text.front() < '0' || text.front() > '9') return {};
        std::int64_t value = 0;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value % 8 != 0) return {};
        return value;
    }
    inline bool Mirroring(std::string_view value)
    {
        return value == "None" || value == "Source" || value == "Destination";
    }
    inline std::optional<std::uint32_t> Unsigned32(Json const& object, char const* key, std::uint32_t maximum)
    {
        auto item = object.find(key);
        if (item == object.end() || !item->is_number_integer() ||
            (!item->is_number_unsigned() && item->get<std::int64_t>() < 0))
            return {};
        auto value = item->get<std::uint64_t>();
        if (value > maximum) return {};
        return static_cast<std::uint32_t>(value);
    }
    inline bool StaticMac(std::string const& text)
    {
        if (text.size()!=12 && text.size()!=17) return false;
        unsigned first=0; bool nonzero=false; char separator=text.size()==17 ? text[2] : 0;
        if (separator && separator!='-' && separator!=':') return false;
        auto hex=[](char c) { return c>='0'&&c<='9' ? c-'0' : c>='a'&&c<='f' ? c-'a'+10 : c>='A'&&c<='F' ? c-'A'+10 : -1; };
        for (unsigned i=0;i<6;++i)
        {
            auto offset=i*(separator?3:2); int high=hex(text[offset]),low=hex(text[offset+1]);
            if (high<0 || low<0 || (separator && i<5 && text[offset+2]!=separator)) return false;
            unsigned value=high*16+low; if (!i) first=value; nonzero|=value!=0;
        }
        return nonzero && !(first&1);
    }
    inline State Read(Json const& value, std::string const& vm, std::string const& device)
    {
        State result;
        if (!value.is_object()) return result;
        for (auto key : {"VMId", "Id", "Revision"}) if (!value.contains(key) || !value.at(key).is_string()) return result;
        result.VMId=value.at("VMId").get<std::string>(); result.Id=value.at("Id").get<std::string>(); result.Revision=value.at("Revision").get<std::string>();
        auto key=HcnNetworkOwnership::GuidKey(vm);
        if (key.empty() || key!=HcnNetworkOwnership::GuidKey(result.VMId) || result.Id!=device || (!device.starts_with("Nic:") || device.size()<=4) || !Revision(result.Revision)) return result;
        result.Valid=true;
        result.ProtectedNetwork=Boolean(value,"ProtectedNetwork"); result.GuestDeviceNaming=Boolean(value,"GuestDeviceNaming");
        result.DhcpGuard=Boolean(value,"DhcpGuard"); result.RouterGuard=Boolean(value,"RouterGuard"); result.Spoofing=Boolean(value,"Spoofing"); result.DynamicMac=Boolean(value,"DynamicMacAddressEnabled");
        auto support=value.contains("Supports") && value.at("Supports").is_object() ? value.at("Supports") : Json::object();
        auto available=[&](char const* name) { auto item=Boolean(support,name); return item && *item; };
        result.FeaturesAvailable=available("Features") && result.ProtectedNetwork.has_value() && result.GuestDeviceNaming.has_value();
        result.GuardAvailable=available("Guard") && result.DhcpGuard.has_value() && result.RouterGuard.has_value() && result.Spoofing.has_value();
        if (value.contains("MacAddress") && value.at("MacAddress").is_string())
        { result.MacAddress=value.at("MacAddress").get<std::string>(); result.MacAvailable=available("Mac") && result.DynamicMac.has_value() && (*result.DynamicMac || StaticMac(result.MacAddress)); }
        if (value.contains("VlanMode") && value.at("VlanMode").is_string()) result.VlanMode=value.at("VlanMode").get<std::string>();
        if (value.contains("VlanId") && value.at("VlanId").is_number_integer() && value.at("VlanId")>=0 && value.at("VlanId")<=4094)
        {
            auto id=value.at("VlanId").get<unsigned>();
            if ((result.VlanMode=="Untagged" && id==0) || (result.VlanMode=="Access" && id>=1)) result.VlanId=id;
        }
        result.VlanAvailable=available("Vlan") && result.VlanId.has_value();
        auto readBandwidth = [&](char const* name) -> std::optional<std::int64_t> {
            auto item = value.find(name);
            if (item == value.end() || !item->is_string()) return {};
            return Bandwidth(item->get_ref<std::string const&>());
        };
        result.MinimumBandwidth = readBandwidth("MinimumBandwidth");
        result.MaximumBandwidth = readBandwidth("MaximumBandwidth");
        result.BandwidthAvailable = available("Bandwidth") && result.MinimumBandwidth && result.MaximumBandwidth;
        if (auto item = value.find("PortMirroring"); item != value.end() && item->is_string() &&
            Mirroring(item->get_ref<std::string const&>()))
            result.PortMirroring = item->get<std::string>();
        result.MirroringAvailable = available("Mirroring") && result.PortMirroring.has_value();
        result.AllowTeaming = Boolean(value, "AllowTeaming");
        result.TeamingAvailable = available("Teaming") && result.AllowTeaming.has_value();
        result.VmqWeight = Unsigned32(value, "VmqWeight", 100);
        result.VmqAvailable = available("Vmq") && result.VmqWeight.has_value();
        result.IpsecOffloadMaximumSecurityAssociation = Unsigned32(value, "IpsecOffloadMaximumSecurityAssociation", UINT32_MAX);
        result.IpsecAvailable = available("Ipsec") && result.IpsecOffloadMaximumSecurityAssociation.has_value();
        return result;
    }
}
