#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <string>
#include <algorithm>
#include <cctype>

namespace NanaBox::HcnNetworkOwnership
{
    using Json = nlohmann::json;
    // HNS omits enum-zero NAT in native query replies. Normalize replies only;
    // creation requests and persisted ownership records still require Type.
    // Microsoft/hcsshim hcn/hcnnetwork.go uses the same NAT readback default.
    inline Json NormalizeNetworkQuery(Json Properties)
    {
        if (Properties.is_object() && !Properties.contains("Type"))
            Properties["Type"] = "NAT";
        return Properties;
    }
    // OS-free seam: never infer provenance from a display name.
    // Inspection evidence only. A policy name is not a MAC/GUID-bound uplink,
    // and HCN network properties do not witness a real DHCP lease exchange.
    inline Json DescribeTransparentInspection(Json const& input, bool managed)
    {
        Json result = {{"Mode", "Unknown"}, {"Managed", managed}, {"GuidedCreationAvailable", false},
            {"UplinkIdentityVerified", false}, {"ExternalDhcpVerified", false},
            {"UplinkEvidence", "Unavailable"}, {"ReportedAdapterNames", Json::array()},
            {"InterfaceConstraintCount", 0}, {"Reason", "Independent physical uplink identity and host-network recovery are required."}};
        if (!input.is_object()) return result;
        auto properties = NormalizeNetworkQuery(input);
        auto const& type = properties.at("Type");
        if (!type.is_string() || type.get_ref<std::string const&>().empty()) return result;
        result["Mode"] = type;
        if (type != "Transparent")
        {
            result["UplinkEvidence"] = "NotTransparent";
            return result;
        }
        if (!properties.contains("Policies"))
        {
            result["UplinkEvidence"] = "NotReported";
            return result;
        }
        auto const& policies = properties.at("Policies");
        if (!policies.is_array() || policies.size() > 256) return result;
        Json names = Json::array();
        unsigned constraints = 0;
        for (auto const& policy : policies)
        {
            if (!policy.is_object() || !policy.contains("Type") || !policy.at("Type").is_string()) return result;
            auto const& kind = policy.at("Type");
            if (kind != "NetAdapterName" && kind != "InterfaceConstraint") continue;
            if (!policy.contains("Settings") || !policy.at("Settings").is_object()) return result;
            if (kind == "InterfaceConstraint") { ++constraints; continue; }
            auto const& settings = policy.at("Settings");
            if (!settings.contains("NetworkAdapterName") || !settings.at("NetworkAdapterName").is_string()) return result;
            auto const& name = settings.at("NetworkAdapterName").get_ref<std::string const&>();
            if (name.empty() || name.size() > 256 ||
                std::any_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
                return result;
            names.push_back(name);
        }
        result["UplinkEvidence"] = names.empty() && !constraints ? "NotReported" :
            (names.size() > 1 || constraints > 1 ? "MultiplePolicyEntries" : "PolicyHintsOnly");
        result["ReportedAdapterNames"] = std::move(names);
        result["InterfaceConstraintCount"] = constraints;
        return result;
    }

    inline std::string GuidKey(std::string Text)
    {
        if (Text.size() == 38 && Text.front() == '{' && Text.back() == '}')
            Text = Text.substr(1, 36);
        if (Text.size() != 36) return {};
        for (size_t Index = 0; Index < Text.size(); ++Index)
        {
            if (Index == 8 || Index == 13 || Index == 18 || Index == 23)
            { if (Text[Index] != '-') return {}; }
            else if (!std::isxdigit(static_cast<unsigned char>(Text[Index]))) return {};
        }
        std::transform(Text.begin(), Text.end(), Text.begin(),
            [](unsigned char Value) { return static_cast<char>(std::tolower(Value)); });
        if (Text == "00000000-0000-0000-0000-000000000000") return {};
        return Text;
    }

    inline Json MakeRecord(std::string const& Id, Json const& Properties)
    {
        if (!Properties.is_object() || !Properties.contains("ID") || !Properties["ID"].is_string() ||
            !Properties.contains("Name") || !Properties["Name"].is_string() ||
            !Properties.contains("Type") || !Properties["Type"].is_string() ||
            !Properties.contains("Flags") || !Properties["Flags"].is_number_integer() ||
            Properties["Flags"] < 0) return nullptr;
        auto Key = GuidKey(Id);
        auto Name = Properties["Name"].get<std::string>();
        auto Type = Properties["Type"].get<std::string>();
        auto Flags = Properties["Flags"].get<std::uint64_t>();
        // Exclude the system Default Switch, nonpersistent, and mirrored networks.
        if (Key.empty() || Key != GuidKey(Properties["ID"].get<std::string>()) ||
            Key == "c08cb7b8-9b3c-408e-8e30-5e16a3aeb444" ||
            !Name.starts_with("NanaBox.Managed.") || Name.size() <= 16 || Type.empty() ||
            Flags > UINT32_MAX || !(Flags & 16u) || (Flags & (4u | 8u | 64u))) return nullptr;
        return {{"Version", 1}, {"Kind", "Network"}, {"Id", Key}, {"Name", Name}, {"Type", Type}};
    }

    inline bool LegacyCandidate(std::string const& Id, Json const& Properties)
    {
        if (MakeRecord(Id, Properties).is_null()) return false;
        if (Properties["Type"] != "ICS" || !Properties.contains("IsolateSwitch") ||
            !Properties["IsolateSwitch"].is_boolean() || !Properties["IsolateSwitch"].get<bool>()) return false;
        auto Flags = Properties["Flags"].get<std::uint64_t>();
        return Flags == 19u || Flags == 275u; // historical default with optional firewall
    }

    inline bool Matches(Json const& Record, std::string const& Id, Json const& Properties)
    {
        auto Expected = MakeRecord(Id, Properties);
        return !Expected.is_null() && Record == Expected;
    }
}
