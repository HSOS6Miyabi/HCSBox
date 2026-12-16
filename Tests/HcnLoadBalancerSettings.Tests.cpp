// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcnLoadBalancerSettings.h"
#include <iostream>

int main()
{
    using namespace NanaBox::HcnLoadBalancerSettings;
    unsigned Failures = 0, Checks = 0;
    auto Check = [&](bool Value, char const* Name)
    {
        ++Checks;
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
    // Exercise the actual one-shot editor state, not just the writable shape.
    std::string const Selected = "{ABCDEF00-0000-4000-8000-000000000001}";
    std::string const Other = "abcdef00-0000-4000-8000-000000000002";
    std::string const Member = "abcdef00-0000-4000-8000-000000000003";
    auto Native = Original;
    Native["ID"] = "abcdef00-0000-4000-8000-000000000001";
    Native["Owner"] = "owner";
    Native["HostComputeEndpoints"] = Json::array({Member});
    Json Inspect = {{"Kind", "LoadBalancer"}, {"Id", Selected}, {"Managed", true},
        {"ModificationCapability", {{"Supported", true}}}, {"Properties", Native}};
    EditSession Editor;
    Check(Editor.Take(Selected, true).is_null(), "expert cannot edit without inspect");
    Editor.Inspect(Selected, Inspect, true);
    Check(Editor.Refresh(Inspect) && Editor.Refresh(Inspect), "duplicate notifications retain unchanged inspection");
    auto Baseline = Editor.Take(Selected, false);
    Editor.Clear(); // The UI resets its selection evidence before building the payload.
    auto Guided = BuildGuided(Baseline, Json::array({Member}), "192.0.2.20", 6, 8081, 80);
    Check(!Guided.contains("ID") && !Guided.contains("Owner") && !Guided.contains("Version") &&
        Guided.at("PortMappings").at(1) == Native.at("PortMappings").at(1), "proof survives reset but never reaches HCN");
    Check(Editor.Take(Selected, false).is_null(), "only one request per inspection");
    Editor.Inspect(Selected, Inspect, false);
    Check(Editor.Take(Selected, false).is_null(), "unavailable guided form cannot edit");
    Editor.Inspect(Selected, Inspect, false);
    Check(Editor.Take(Selected, true) == Baseline, "expert uses the same identity proof");
    Editor.Inspect(Selected, Inspect, true);
    Check(Editor.Take(Other, true).is_null(), "changed selection revokes even expert editing");

    auto Stale = [&](Json const& reply, char const* reason)
    {
        Editor.Inspect(Selected, Inspect, true);
        Check(!Editor.Refresh(reply) && Editor.Take(Selected, true).is_null(), reason);
        Check(Editor.Refresh(Inspect) && Editor.Take(Selected, true).is_null(), "callback never rearms");
        Editor.Inspect(Selected, reply, true);
        Check(Editor.Take(Selected, true).is_null(), "unverified inspect cannot arm");
    };
    Stale(nullptr, "failed refresh revokes");
    auto Invalid = Inspect;
    Invalid["Managed"] = false;
    Stale(Invalid, "ownership lost");
    Invalid = Inspect;
    Invalid["Success"] = false;
    Stale(Invalid, "unsuccessful inspect with stale properties");
    Invalid = Inspect;
    Invalid["ModificationCapability"]["Supported"] = false;
    Stale(Invalid, "capability lost");
    Invalid = Inspect;
    Invalid["Id"] = Other;
    Stale(Invalid, "wrong envelope identity");
    Invalid = Inspect;
    Invalid["Properties"]["ID"] = Other;
    Stale(Invalid, "wrong provider identity");
    Invalid = Inspect;
    Invalid["Properties"].erase("ID");
    Stale(Invalid, "missing provider identity");
    Invalid = Inspect;
    Invalid["Properties"]["Owner"] = 3;
    Stale(Invalid, "invalid owner type");
    Invalid = Inspect;
    Invalid["Properties"]["Version"] = -1;
    Stale(Invalid, "invalid version");

    Check(MatchesSnapshot(Selected, Baseline, Native), "canonical and braced GUIDs compare equally");
    Check(!MatchesSnapshot(Selected, nullptr, Native) && !MatchesSnapshot(Selected, Writable(Native), Native) &&
        !MatchesSnapshot(Other, Baseline, Native), "no blind replacement or cross-selection reuse");
    auto Changed = [&](Json const& properties, char const* reason)
    {
        auto live = Inspect;
        live["Properties"] = properties;
        Editor.Inspect(Selected, Inspect, true);
        Check(!MatchesSnapshot(Selected, Baseline, properties) && !Editor.Refresh(live) &&
            Editor.Take(Selected, true).is_null(), reason);
    };
    auto Fresh = Native;
    Fresh["Health"] = {{"LastError", 1}};
    Check(MatchesSnapshot(Selected, Baseline, Fresh), "health alone is not an edit");
    Fresh["Version"] = 8;
    Changed(Fresh, "external revision change");
    Fresh = Native;
    Fresh["Owner"] = "different";
    Changed(Fresh, "owner change under the same GUID");
    Fresh = Native;
    Fresh["PortMappings"][1]["InternalPort"] = 5353;
    Changed(Fresh, "external edit to a later mapping");
    Fresh = Native;
    Fresh["HostComputeEndpoints"] = Json::array({Other});
    Changed(Fresh, "external backend change");

    for (auto const& value : {Json(1.75), Json(4294967376ull), Json(-4294967216ll)})
    {
        Fresh = Native;
        Fresh["PortMappings"][0]["ExternalPort"] = value;
        bool Refused = false;
        try { (void)ReadGuided(Fresh); } catch (std::invalid_argument const&) { Refused = true; }
        Check(Refused, "reject lossy first-mapping conversion");
    }
    Json Endpoint = {{"ID", Member}, {"Owner", "NanaBox.ResourceManager"}};
    auto Lookup = [&](std::string const& id) { return id == Member ? Endpoint : Json(nullptr); };
    Check(VerifyEndpoints(Guided, Lookup), "registered live backend");
    auto Duplicate = Guided;
    Duplicate["HostComputeEndpoints"].push_back("{ABCDEF00-0000-4000-8000-000000000003}");
    Check(!VerifyEndpoints(Duplicate, Lookup), "duplicate backend after normalization");
    Endpoint["Owner"] = 9;
    Check(!VerifyEndpoints(Guided, Lookup), "malformed backend owner");
    Endpoint["Owner"] = "different";
    Check(!VerifyEndpoints(Guided, Lookup), "backend owner mismatch");
    Endpoint["Owner"] = "NanaBox.ResourceManager";
    Endpoint["ID"] = Other;
    Check(!VerifyEndpoints(Guided, Lookup), "wrong backend identity");
    Endpoint = nullptr;
    Check(!VerifyEndpoints(Guided, Lookup), "missing backend");

    auto After = Guided;
    After["ID"] = Selected;
    After["Owner"] = "owner";
    After["Version"] = 8;
    After["HostComputeEndpoints"][0] = "{ABCDEF00-0000-4000-8000-000000000003}";
    auto Observe = [&](bool registered = true) { return Readback(Selected, Baseline, Guided, After, registered); };
    Check(Observe().at("Status") == "Matches", "readback compares requested fields and canonical backend IDs");
    Check(Observe(false).is_null(), "lost registration withholds properties");
    After["PortMappings"][0]["InternalPort"] = 81;
    Check(Observe().at("Status") == "Differs", "provider returned different mapping");
    After.erase("PortMappings");
    Check(Observe().at("Status") == "Unavailable", "provider omitted requested mapping");
    After["Owner"] = "different";
    Check(Observe().is_null(), "post-apply owner change withholds properties");
    After.erase("Owner");
    Check(Observe().is_null(), "missing post-apply owner withholds properties");
    After["Owner"] = "owner";
    After["ID"] = Other;
    Check(Observe().is_null(), "post-apply identity mismatch withholds properties");
    std::cout << "HcnLoadBalancerSettings: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
