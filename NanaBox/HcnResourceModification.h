// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include "HcnDnsReadback.h"
#include "HcnEndpointKinds.h"
#include <stdexcept>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <Windows.h>
#include <in6addr.h>
#include <ip2string.h>

#pragma comment(lib, "ntdll.lib")

namespace NanaBox::HcnResourceModification
{
    using Json = nlohmann::json;
    inline void Require(bool condition, char const* message)
    { if (!condition) throw std::invalid_argument(message); }
    inline void Keys(Json const& value, std::initializer_list<char const*> keys)
    {
        Require(value.is_object(), "Expected an object.");
        for (auto const& item : value.items())
        {
            bool found = false;
            for (auto key : keys) if (item.key() == key) found = true;
            Require(found, "Unknown or read-only modification field.");
        }
    }
    inline void Text(Json const& value) { Require(value.is_string(), "Expected text."); }
    inline void Guid(Json const& value)
    { Text(value); Require(!HcnNetworkOwnership::GuidKey(value.get<std::string>()).empty(), "Expected a nonzero GUID."); }
    inline void Strings(Json const& value)
    { Require(value.is_array(), "Expected a string list."); for (auto const& entry : value) Text(entry); }
    inline unsigned Decimal(std::string const& text, unsigned maximum)
    {
        Require(!text.empty(), "Expected a decimal number.");
        unsigned result=0;
        for(auto c:text) { Require(c >= '0' && c <= '9', "Expected decimal digits."); Require(result <= maximum / 10, "Number is out of range."); result=result*10+(c-'0'); Require(result <= maximum, "Number is out of range."); }
        return result;
    }
    // This editor deliberately supports IPv4 prefixes; IPv6 needs a separate typed editor.
    inline void Ipv4(std::string const& text, bool prefix)
    {
        auto slash=text.find('/');
        Require(prefix ? slash != std::string::npos : slash == std::string::npos, "Expected an IPv4 address or network prefix.");
        auto address=text.substr(0,slash); unsigned long bits=0; size_t offset=0;
        for(unsigned index=0;index<4;++index)
        {
            auto end=address.find('.',offset);
            Require(index==3 ? end==std::string::npos : end!=std::string::npos, "Expected four IPv4 octets.");
            auto part=address.substr(offset,end==std::string::npos?end:end-offset);
            Require(!part.empty() && (part.size()==1 || part.front()!='0'), "IPv4 octets must not have leading zeros.");
            bits=(bits<<8)|Decimal(part,255); offset=end+1;
        }
        if(prefix)
        {
            unsigned length=Decimal(text.substr(slash+1),32);
            unsigned long mask=length==0 ? 0 : (0xffffffffUL << (32-length)) & 0xffffffffUL;
            Require((bits & (~mask & 0xffffffffUL))==0, "Subnet prefix must have zero host bits.");
        }
    }
    inline void ValidateDns(Json const& settings)
    {
        Keys(settings, {"Domain", "Search", "ServerList", "Options"});
        for (auto const& field : settings.items())
        {
            if (field.key() == "Domain") Text(field.value());
            else Strings(field.value());
        }
        if (settings.contains("ServerList"))
            for (auto const& server : settings.at("ServerList"))
            {
                auto const& address = server.get_ref<std::string const&>();
                if (address.find(':') == std::string::npos)
                    Ipv4(address, false);
                else
                {
                    IN6_ADDR parsed{};
                    PCSTR terminator = nullptr;
                    auto start = address.c_str();
                    Require(::RtlIpv6StringToAddressA(start, &terminator, &parsed) == 0 &&
                        terminator == start + address.size(), "Expected an IPv6 address literal.");
                }
            }
    }

    inline std::string_view TrimDnsInput(std::string_view value)
    {
        constexpr std::string_view whitespace = " \t\r\n";
        auto first = value.find_first_not_of(whitespace);
        if (first == std::string_view::npos) return {};
        return value.substr(first, value.find_last_not_of(whitespace) - first + 1);
    }

    inline void ValidateGuidedDnsName(std::string_view name)
    {
        if (name.ends_with('.')) name.remove_suffix(1);
        Require(!name.empty() && name.size() <= 253, "Invalid DNS name length.");
        auto alphanumeric = [](char ch)
        {
            return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
        };
        for (;;)
        {
            auto dot = name.find('.');
            auto label = name.substr(0, dot);
            Require(!label.empty() && label.size() <= 63 &&
                alphanumeric(label.front()) && alphanumeric(label.back()), "Invalid DNS name label.");
            for (char ch : label)
                Require(alphanumeric(ch) || ch == '-', "Use ASCII DNS names or their Punycode form.");
            if (dot == std::string_view::npos) return;
            name.remove_prefix(dot + 1);
        }
    }

    inline Json BuildGuidedNetworkDns(std::string_view domain, std::string_view search,
        std::string_view servers)
    {
        auto lines = [](std::string_view value)
        {
            Json result = Json::array();
            while (!value.empty())
            {
                auto end = value.find_first_of("\r\n");
                auto line = TrimDnsInput(value.substr(0, end));
                if (!line.empty()) result.push_back(std::string(line));
                if (end == std::string_view::npos) break;
                value.remove_prefix(end + 1);
            }
            return result;
        };

        Json settings = Json::object();
        domain = TrimDnsInput(domain);
        if (!domain.empty())
        {
            ValidateGuidedDnsName(domain);
            settings["Domain"] = std::string(domain);
        }
        auto suffixes = lines(search);
        for (auto const& suffix : suffixes) ValidateGuidedDnsName(suffix.get_ref<std::string const&>());
        if (!suffixes.empty()) settings["Search"] = std::move(suffixes);
        auto addresses = lines(servers);
        if (!addresses.empty()) settings["ServerList"] = std::move(addresses);
        ValidateDns(settings);
        return settings;
    }

    inline void Subnet(Json const& value, bool ipSubnet)
    {
        if (ipSubnet) Keys(value, {"ID", "Name", "SchemaVersion", "IpAddressPrefix", "Flags"});
        else Keys(value, {"ID", "Name", "SchemaVersion", "IpAddressPrefix", "Policies", "Routes", "IpSubnets"});
        if (value.contains("ID")) Guid(value.at("ID"));
        if (value.contains("Name")) Text(value.at("Name"));
        Text(value.at("IpAddressPrefix"));
        Ipv4(value.at("IpAddressPrefix").get<std::string>(), true);
        if (value.contains("Flags")) Require(value.at("Flags").is_number_integer() && value.at("Flags") >= 0 && value.at("Flags") <= 3, "Invalid IP subnet flags.");
        if (value.contains("SchemaVersion"))
        { Keys(value.at("SchemaVersion"), {"Major", "Minor"}); Require(value.at("SchemaVersion").at("Major") == 2 && value.at("SchemaVersion").at("Minor").is_number_integer() && value.at("SchemaVersion").at("Minor") <= 6 && value.at("SchemaVersion").at("Minor") >= 0, "Unsupported nested schema version."); }
        if (value.contains("SchemaVersion"))
        {
            auto minor=value.at("SchemaVersion").at("Minor").get<unsigned>();
            Require(!ipSubnet || minor >= 3, "IP subnet prefixes require nested schema 2.3 or newer.");
            Require(!value.contains("Flags") || minor >= 5, "IP subnet flags require nested schema 2.5 or newer.");
            Require(!value.contains("IpSubnets") || minor >= 3, "IP subnet children require nested schema 2.3 or newer.");
        }
        if (value.contains("IpSubnets"))
        { Require(value.at("IpSubnets").is_array(), "Expected IP subnet list."); for (auto const& entry : value.at("IpSubnets")) Subnet(entry, true); }
        if (value.contains("Policies"))
        {
            Require(value.at("Policies").is_array(), "Expected subnet policies.");
            for (auto const& entry : value.at("Policies"))
            { Keys(entry, {"Type", "Settings"}); Require(entry.at("Type") == "VLAN" || entry.at("Type") == "VSID", "Unsupported subnet policy."); Keys(entry.at("Settings"), {"IsolationId"}); auto id=entry.at("Settings").at("IsolationId"); Require(id.is_number_integer() && id >= 0 && id <= (entry.at("Type") == "VLAN" ? 4094 : 16777215), "Invalid isolation ID."); }
        }
        if (value.contains("Routes"))
        {
            Require(value.at("Routes").is_array(), "Expected routes.");
            for (auto const& entry : value.at("Routes"))
            { Keys(entry, {"NextHop", "DestinationPrefix", "Metric"}); Text(entry.at("NextHop")); Text(entry.at("DestinationPrefix")); Ipv4(entry.at("NextHop").get<std::string>(), false); Ipv4(entry.at("DestinationPrefix").get<std::string>(), true); if(entry.contains("Metric")) Require(entry.at("Metric").is_number_integer() && entry.at("Metric") >= 0 && entry.at("Metric") <= 65535, "Invalid route metric."); }
        }
    }
    inline Json Capabilities(std::string const& kind, unsigned long build)
    {
        Json result=Json::array();
        for(auto resource : {"Policy", "DNS", "Extension", "Subnet", "IPSubnet", "Port"})
        {
            std::string name=resource;
            if(kind == "Endpoint" ? (name != "Policy" && name != "Port") : (name == "Port")) continue;
            bool subnet=name == "Subnet" || name == "IPSubnet";
            bool supported=build >= (subnet ? 19041UL : 17763UL) && name != "Port";
            result.push_back({{"ResourceType", name}, {"Supported", supported},
                {"MinimumBuild", subnet ? 19041 : 17763}, {"SchemaVersion", {{"Major", 2}, {"Minor", subnet ? 6 : 0}}},
                {"Operations", name == "Port" ? Json::array() : (name == "DNS" || name == "Extension" ? Json::array({"Update"}) : Json::array({"Add", "Remove", "Update"}))},
                {"Reason", name == "Port" ? "Independent VM and switch-port provenance is unavailable." : (supported ? "" : "Host version is unavailable or below the schema minimum.")}});
        }
        return result;
    }
    // Pure request seam. OS build comes from a trusted host observation, never caller JSON.
    inline void ValidatePolicies(Json const& settings, bool network, unsigned long build)
    {
        Keys(settings, {"Policies"});
        auto const& policies = settings.at("Policies");
        Require(policies.is_array() && !policies.empty() && policies.size() <= 256,
            "Select between 1 and 256 HCN policies.");
        for (size_t i = 0; i < policies.size(); ++i)
        {
            auto const& policy = policies.at(i);
            Keys(policy, {"Type", "Settings"});
            auto const& type = policy.at("Type").get_ref<std::string const&>();
            if (network)
            {
                Require(type != "NetAdapterName" && type != "InterfaceConstraint",
                    "Physical uplink policy changes require independent uplink identity and host-network recovery.");
                Require(type == "SourceMacAddress" || type == "VSwitchExtension" || type == "ProviderAddress" ||
                    type == "DrMacAddress" || type == "AutomaticDNS" || type == "RemoteSubnetRoute" ||
                    type == "VxlanPort" || type == "HostRoute" || type == "SetPolicy" || type == "L4Proxy" ||
                    type == "LayerConstraint" || type == "NetworkACL",
                    "Unsupported HCN network policy type.");
            }
            else
            {
                bool const newer = type == "Encryption" || type == "VLAN" || type == "InterfaceParameters" ||
                    type == "L4WFPPROXY";
                Require(type != "InterfaceConstraint", "Interface constraints require independently verified adapter provenance.");
                Require(type != "Iov" && type != "TierAcl",
                    "This policy requires a newer HCN schema capability that the runtime cannot verify.");
                Require(newer || type == "PortMapping" || type == "ACL" || type == "QOS" || type == "L2Driver" ||
                    type == "OutBoundNAT" || type == "SDNRoute" || type == "L4Proxy" || type == "ProviderAddress" ||
                    type == "PortName" || type == "EncapOverhead", "Unsupported HCN endpoint policy type.");
                // Microsoft's published build table jumps from 2.0 to 2.6.
                // 19041 is the conservative verified floor for 2.1/2.4/2.5.
                Require(!newer || build >= 19041, "This endpoint policy requires Windows build 19041 or newer.");
            }
            auto const& options = policy.at("Settings");
            Require(options.is_object(), "HCN policy Settings must be an object.");
            if (type == "VLAN" || type == "EncapOverhead")
            {
                auto key = type == "VLAN" ? "IsolationId" : "Overhead";
                Keys(options, {key});
                auto const& value = options.at(key);
                auto maximum = type == "VLAN" ? 4094ull : 65535ull;
                Require(value.is_number_integer() && value.get<unsigned long long>() <= maximum,
                    "HCN policy integer is out of range.");
            }
            for (size_t prior = 0; prior < i; ++prior)
                Require(policy != policies.at(prior), "Duplicate HCN policy.");
        }
    }

    inline Json Build(std::string const& kind, Json const& request, unsigned long build,
        Json const& current, Json const& expected)
    {
        Require(current == expected, "Resource changed after inspection; inspect again.");
        Keys(request, {"ResourceType", "RequestType", "Settings"});
        auto resource = request.at("ResourceType").get<std::string>();
        auto operation = request.at("RequestType").get<std::string>();
        auto settings = request.at("Settings");
        Require(build >= 17763, "HCN schema 2.0 requires Windows build 17763 or newer.");
        Require(operation == "Add" || operation == "Remove" || operation == "Update", "Unsupported modification verb.");
        Require((kind == "Network" && (resource == "Policy" || resource == "DNS" || resource == "Extension" || resource == "Subnet" || resource == "IPSubnet")) || (kind == "Endpoint" && (resource == "Policy" || resource == "Port")), "Unsupported resource modification.");
        if (resource == "Policy")
            ValidatePolicies(settings, kind == "Network", build);
        else if (resource == "DNS")
        {
            Require(operation == "Update", "DNS supports Update only in this editor.");
            ValidateDns(settings);
        }
        else if (resource == "Extension")
        { Require(operation == "Update", "Extension supports Update only."); Keys(settings, {"Id", "IsEnabled"}); Guid(settings.at("Id")); Require(settings.at("IsEnabled").is_boolean(), "IsEnabled must be boolean."); }
        else if (resource == "Subnet" || resource == "IPSubnet")
        {
            Require(build >= 19041, "Subnet/IPSubnet requires schema 2.6 / Windows build 19041 or newer.");
            if(resource == "Subnet") Keys(settings, {"Subnets"});
            else { Keys(settings, {"SubnetId", "IpSubnets"}); Guid(settings.at("SubnetId")); }
            auto const& list=settings.at(resource == "Subnet" ? "Subnets" : "IpSubnets");
            Require(list.is_array() && !list.empty(), "Select at least one subnet.");
            for(auto const& entry:list) Subnet(entry, resource == "IPSubnet");
        }
        else
        {
            Keys(settings, {"PortId", "VirtualNicName", "VirtualMachineId"});
            Guid(settings.at("PortId"));
            if(settings.contains("VirtualMachineId")) Guid(settings.at("VirtualMachineId"));
            if(settings.contains("VirtualNicName")) Text(settings.at("VirtualNicName"));
            // A well-formed VmEndpointRequest is not ownership proof. No VM/port
            // provenance exists in the current resource registry. Fail closed.
            throw std::invalid_argument("Endpoint Port requires independently verified VM and switch-port provenance; unavailable in this version. Namespace and remote endpoint ports remain read-only.");
        }
        return {{"ResourceType", resource}, {"RequestType", operation}, {"Settings", settings}};
    }
    inline std::string ResourceGuid(Json const& properties)
    {
        Require(properties.is_object(), "HCN returned non-object properties.");
        auto id = HcnNetworkOwnership::GuidKey(properties.at("ID").get<std::string>());
        Require(!id.empty(), "HCN returned an invalid resource identity.");
        return id;
    }
    inline void VerifyReadbackIdentity(std::string const& kind, Json const& before, Json const& after)
    {
        Require(ResourceGuid(before) == ResourceGuid(after),
            "HCN returned a different resource after successful modification; inspect before retrying.");
        auto same = [&](char const* key) {
            return before.contains(key) == after.contains(key) &&
                (!before.contains(key) || before.at(key) == after.at(key));
        };
        Require(same("Name"), "HCN resource name changed during modification; inspect before retrying.");
        if (kind == "Network")
        {
            Require(HcnNetworkOwnership::NormalizeNetworkQuery(before).at("Type") ==
                HcnNetworkOwnership::NormalizeNetworkQuery(after).at("Type"),
                "HCN network mode changed during modification; inspect before retrying.");
        }
        else
        {
            auto original = HcnEndpointKinds::Classify(before);
            Require(original != HcnEndpointKinds::Location::Unknown && original == HcnEndpointKinds::Classify(after),
                "HCN endpoint location changed or could not be verified; inspect before retrying.");
            auto network = [](Json const& props) {
                if (!props.contains("HostComputeNetwork")) return std::string{};
                auto guid = HcnNetworkOwnership::GuidKey(props.at("HostComputeNetwork").get<std::string>());
                Require(!guid.empty(), "HCN endpoint network identity is malformed; inspect before retrying.");
                return guid;
            };
            Require(network(before) == network(after),
                "HCN endpoint network changed during modification; inspect before retrying.");
        }
    }

    // Injectable effects let offline tests verify CAS, apply-once and readback failure.
    template<class Query, class Apply>
    Json Execute(std::string const& kind, Json const& request, unsigned long build,
        Json const& expected, Query query, Apply apply, std::string const& selectedId = {})
    {
        auto before=query();
        if (!selectedId.empty())
            Require(ResourceGuid(before) == HcnNetworkOwnership::GuidKey(selectedId),
                "HCN did not return the selected resource; inspect before modifying.");
        VerifyReadbackIdentity(kind, before, before);
        auto payload=Build(kind, request, build, before, expected);
        apply(payload);
        Json result={{"Applied", true}, {"ReadbackSucceeded", false}};
        bool const dns = kind=="Network" && payload.at("ResourceType")=="DNS";
        if(dns)result["RequestedSettingsReadback"]={{"Scope","ExplicitHcnNetworkDnsFields"},{"Status","Unavailable"}};
        try
        {
            auto after = query();
            VerifyReadbackIdentity(kind, before, after);
            if(dns)result["RequestedSettingsReadback"]=HcnDnsReadback::Compare(payload.at("Settings"),after);
            result["Properties"] = std::move(after);
            result["ReadbackSucceeded"] = true;
        }
        catch(std::exception const& error) { result["ReadbackError"]=error.what(); }
        catch(...) { result["ReadbackError"]="Property query failed after successful modification; inspect before retrying."; }
        return result;
    }
}
