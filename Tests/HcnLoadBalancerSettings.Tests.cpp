// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcnLoadBalancerSettings.h"
#include <iostream>

int main()
{
    using namespace NanaBox::HcnLoadBalancerSettings;
    unsigned Failures = 0;
    auto Check = [&](bool Value, char const* Name)
    {
        if (!Value) { ++Failures; std::cerr << "FAIL: " << Name << '\n'; }
    };
    Json Properties = {
        {"ID", "not-submitted"}, {"Owner", "not-submitted"}, {"Version", 7},
        {"SchemaVersion", {{"Major", 2}, {"Minor", 8}}},
        {"Flags", 3}, {"SourceVIP", "192.0.2.1"},
        {"HostComputeEndpoints", {"endpoint-a", "endpoint-b"}},
        {"FrontendVIPs", {"192.0.2.10", "192.0.2.11"}},
        {"PortMappings", Json::array({
            {{"Protocol", 6}, {"ExternalPort", 80}, {"InternalPort", 8080}, {"Flags", 9}, {"DistributionType", 2}},
            {{"Protocol", 17}, {"ExternalPort", 53}, {"InternalPort", 53}, {"Flags", 1}}})}};
    auto Original = Properties;
    auto Updated = BuildGuided(Properties, Json::array({"endpoint-b"}), "192.0.2.12", 17, 443, 8443);
    Check(Properties == Original, "baseline remains immutable");
    Check(Updated.at("Flags") == 3 && Updated.at("SourceVIP") == "192.0.2.1", "LB flags and source VIP preserved");
    Check(Updated.at("FrontendVIPs") == Json::array({"192.0.2.12", "192.0.2.11"}), "only first VIP edited");
    Check(Updated.at("PortMappings").at(1) == Original.at("PortMappings").at(1), "additional mapping preserved");
    auto const& First = Updated.at("PortMappings").at(0);
    Check(First.at("Flags") == 9 && First.at("DistributionType") == 2, "mapping flags and distribution preserved");
    Check(First.at("Protocol") == 17 && First.at("ExternalPort") == 443 && First.at("InternalPort") == 8443,
        "first mapping fields edited");
    Check(Updated.at("HostComputeEndpoints") == Json::array({"endpoint-b"}), "membership explicitly replaced");
    Check(!Updated.contains("ID") && !Updated.contains("Owner") && !Updated.contains("Version"), "read-only fields excluded");
    Check(Updated.at("SchemaVersion") == Properties.at("SchemaVersion"), "schema preserved");
    auto Current = Properties;
    Current["Version"] = 8;
    Current["Health"] = {{"LastError", 0}};
    Check(Writable(Current) == Writable(Properties), "expected comparison ignores read-only observations");
    Current["Flags"] = 0;
    Check(Writable(Current) != Writable(Properties), "expected comparison detects concurrent flags change");
    Current = Properties;
    Current["PortMappings"][1]["InternalPort"] = 5353;
    Check(Writable(Current) != Writable(Properties), "expected comparison detects additional mapping change");
    for (auto const& Sample : {Json{{"Major", 15}, {"Minor", 3}}, Json{{"Major", 15}, {"Minor", 4}},
        Json{{"Major", 16}, {"Minor", 0}}, Json{{"Major", 14}, {"Minor", 99}}})
    {
        auto Supported = Capability({{"Success", true}, {"Output", Sample}}).at("Supported").get<bool>();
        auto Major = Sample.at("Major").get<int>(), Minor = Sample.at("Minor").get<int>();
        Check(Supported == (Major > 15 || (Major == 15 && Minor >= 4)), "HNS capability threshold");
    }
    for (auto const& Response : {Json{{"Success", false}}, Json{{"Success", true}},
        Json{{"Success", true}, {"Output", {{"Major", -1}, {"Minor", 4}}}}})
    {
        bool Rejected = false;
        try { (void)Capability(Response); } catch (std::exception const&) { Rejected = true; }
        Check(Rejected, "malformed or unsuccessful version query rejected");
    }
    std::cout << "HcnLoadBalancerSettings: " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
