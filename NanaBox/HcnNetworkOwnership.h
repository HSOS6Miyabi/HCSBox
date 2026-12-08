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
