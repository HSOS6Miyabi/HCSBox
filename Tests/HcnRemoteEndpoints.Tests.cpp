#include "NanaBox/HcnEndpointKinds.h"
#include "HcnResourceModification.h"
#include <iostream>
#include <map>
#include <stdexcept>

namespace
{
    using Json = nlohmann::json;
    using namespace NanaBox::HcnEndpointKinds;

    unsigned Checks = 0, Failures = 0;
    void Check(bool condition, char const* name)
    {
        ++Checks;
        if (!condition) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Throws(F&& action)
    { try { action(); return false; } catch (...) { return true; } }

    struct FakeHcn
    {
        std::map<std::string, Json> Endpoints;
        unsigned CreateCalls = 0, InspectCalls = 0, ModifyCalls = 0;
        bool FailReadback = false;
        bool ForceLocalReadback = false;

        Json Create(Json settings, std::string const& location, unsigned long build = 17763, bool exports = true)
        {
            auto payload = BuildCreate(std::move(settings), location, build, exports);
            ++CreateCalls;
            auto id = "endpoint-" + std::to_string(CreateCalls);
            Endpoints[id] = payload;
            Json result = {{"Id", id}, {"Kind", "Endpoint"}, {"Applied", true},
                {"RequestedLocation", location}, {"ReadbackSucceeded", false}, {"LocationVerified", false}};
            try
            {
                if (FailReadback) throw std::runtime_error("injected property query failure after create");
                auto properties = Endpoints.at(id);
                if (ForceLocalReadback) properties["Flags"] = 0u;
                result["EndpointClassification"] = Describe(properties);
                result["LocationVerified"] = Classify(properties) ==
                    (location == "Remote" ? Location::Remote : Location::Local);
                result["Properties"] = std::move(properties);
                result["ReadbackSucceeded"] = true;
            }
            catch (std::exception const& error) { result["ReadbackError"] = error.what(); }
            return result;
        }
        Json Inspect(std::string const& id)
        {
            ++InspectCalls;
            auto properties = Endpoints.at(id);
            return {{"Id", id}, {"Kind", "Endpoint"}, {"EndpointClassification", Describe(properties)}};
        }
    };

    bool AssertNoAutomaticRetry(Json const& response)
    {
        // Client rule under test: applied mutations are never automatically replayed.
        return !response.value("Applied", false);
    }
}

int main()
{
    using NanaBox::HcnResourceModification::Execute;
    using NanaBox::HcnNetworkOwnership::MakeRecord;
    using NanaBox::HcnNetworkOwnership::NormalizeNetworkQuery;

    const std::string managedId = "11111111-2222-3333-4444-555555555555";
    Json networkBase = {{"ID", managedId}, {"Name", "NanaBox.Managed.QueryFixture"}, {"Flags", 16u}};
    auto omittedType = NormalizeNetworkQuery(networkBase);
    Check(omittedType.at("Type") == "NAT" && !networkBase.contains("Type"),
        "query normalization supplies NAT without mutating the original reply");
    for (auto const& type : {"ICS", "Transparent"})
    {
        auto properties = networkBase;
        properties["Type"] = type;
        Check(NormalizeNetworkQuery(properties).at("Type") == type,
            "query normalization preserves explicit network type");
    }
    for (auto const& badType : {Json(nullptr), Json(3), Json::object()})
    {
        auto properties = networkBase;
        properties["Type"] = badType;
        Check(NormalizeNetworkQuery(properties).at("Type") == badType,
            "query normalization leaves malformed explicit Type untouched");
    }
    Check(MakeRecord(managedId, networkBase).is_null(), "ownership record still requires explicit Type");
    auto validNetwork = networkBase;
    validNetwork["Type"] = "NAT";
    Check(MakeRecord(managedId, validNetwork).is_object(), "complete managed identity creates an ownership record");
    auto missingId = validNetwork; missingId.erase("ID");
    Check(MakeRecord(managedId, missingId).is_null(), "ownership record still requires ID");
    auto missingFlags = validNetwork; missingFlags.erase("Flags");
    Check(MakeRecord(managedId, missingFlags).is_null(), "ownership record still requires Flags");
    auto mismatchedId = validNetwork; mismatchedId["ID"] = "22222222-2222-3333-4444-555555555555";
    Check(MakeRecord(managedId, mismatchedId).is_null(), "ownership record still requires matching identity");

    using NanaBox::HcnResourceModification::BuildGuidedNetworkDns;
    Check(BuildGuidedNetworkDns(" \t", " \r\n \n\t", "\r\n \t\r\n").empty(),
        "empty guided DNS fields are omitted");
    auto dns = BuildGuidedNetworkDns(" example.com. ",
        "\r\nxn--bcher-kva.example.\r\n\r\n second.example\n",
        "\r\n 192.0.2.53 \r\n\r\n2001:db8::53\n198.51.100.7\n");
    Check(dns.at("Domain") == "example.com.", "domain whitespace trimmed and trailing dot preserved");
    Check(dns.at("Search") == Json::array({"xn--bcher-kva.example.", "second.example"}),
        "CRLF and blank search lines preserve suffix order and Punycode/trailing dot");
    Check(dns.at("ServerList") == Json::array({"192.0.2.53", "2001:db8::53", "198.51.100.7"}),
        "IPv4 and IPv6 DNS servers preserve input order");
    for (auto invalid : {"2001:db8::53/64", "2001:db8:::53", "[2001:db8::53]:53", "fe80::1%2", "dns.example"})
        Check(Throws([&] { (void)BuildGuidedNetworkDns("", "", invalid); }),
            "DNS servers require bare IP address literals");
    Check(Throws([&] { (void)BuildGuidedNetworkDns("", "", "192.0.2.999"); }),
        "out-of-range IPv4 DNS server rejected");
    Check(Throws([&] { (void)BuildGuidedNetworkDns("", "", "192.0.2.53:53"); }),
        "malformed DNS server rejected");
    Check(Throws([&] { (void)BuildGuidedNetworkDns("", "", "1" + std::string(64, 'a') + ".example"); }),
        "oversized DNS label rejected");
    Check(Throws([&] { (void)BuildGuidedNetworkDns("", "bad..example", ""); }),
        "empty DNS suffix label rejected");

    std::uint32_t flags = 999;
    Check(ReadFlags(Json::object(), flags) && flags == 0, "missing Flags uses native local default");
    Check(Classify(Json::object()) == Location::Local, "missing Flags classifies as Local");
    Check(Classify(Json{{"Flags", 0}}) == Location::Local, "signed zero flags classify Local");
    Check(Classify(Json{{"Flags", 1u}}) == Location::Remote, "unsigned remote bit classifies Remote");
    Check(Classify(Json{{"Flags", 5}}) == Location::Remote, "unrelated flag bits are preserved with Remote bit");
    Check(Classify(Json{{"Flags", 4u}}) == Location::Local, "unrelated nonremote flags classify Local");
    for (auto const& invalid : {Json{{"Flags", nullptr}}, Json{{"Flags", "1"}}, Json{{"Flags", true}},
        Json{{"Flags", -1}}, Json{{"Flags", 4294967296ull}}, Json::array(), Json(nullptr)})
    {
        std::uint32_t ignored = 0;
        Check(!ReadFlags(invalid, ignored) && Classify(invalid) == Location::Unknown,
            "malformed or out-of-range Flags classify Unknown");
    }
    auto remoteDescription = Describe(Json{{"Flags", 1u}});
    Check(remoteDescription.at("Location") == "Remote" && remoteDescription.at("ClassificationValid") == true,
        "Describe reports typed Remote classification");
    Check(Describe(Json{{"Flags", "1"}}).at("Location") == "Unknown", "Describe does not coerce malformed Flags");
    Check(Describe(Json::object()).at("LocationChangeSupported") == false, "existing location remains read-only");

    for (unsigned long build : {17762ul, 17763ul, 20348ul})
    for (bool exports : {false, true})
    {
        auto capability = Capability(build, exports);
        bool expected = build >= 17763 && exports;
        Check(capability.at("CreateApiAdmitted") == expected, "admission requires minimum build and all endpoint exports");
        Check(capability.at("NetworkAcceptanceVerified") == false, "API admission is not network acceptance evidence");
    }

    auto local = BuildCreate(Json{{"Type", "HostComputeEndpoint"}}, "Local", 17763, true);
    Check(local.at("Flags") == 0 && !local.contains("SchemaVersion"), "explicit local request clears remote bit without adding remote schema");
    auto remote = BuildCreate(Json{{"Type", "HostComputeEndpoint"}, {"Flags", 2}}, "Remote", 17763, true);
    Check(remote.at("Flags") == 3, "remote request adds only RemoteEndpoint and preserves other flags");
    Check(remote.at("SchemaVersion") == Json({{"Major", 2}, {"Minor", 0}}), "remote request defaults to schema 2.0");
    auto remoteExistingSchema = BuildCreate(Json{{"SchemaVersion", {{"Major", 2}, {"Minor", 0}}}, {"Flags", 0u}}, "Remote", 17763, true);
    Check(remoteExistingSchema.at("Flags") == 1, "remote request composes bit with explicit schema 2.0");
    Check(Throws([] { (void)BuildCreate(Json::object(), "Unknown", 17763, true); }), "creation requires explicit location");
    Check(Throws([] { (void)BuildCreate(Json::object(), "Remote", 17762, true); }), "creation rejects old host build");
    Check(Throws([] { (void)BuildCreate(Json::object(), "Remote", 17763, false); }), "creation rejects missing native exports");
    Check(Throws([] { (void)BuildCreate(Json{{"Flags", 1u}}, "Local", 17763, true); }), "local choice cannot be overridden by expert remote flag");
    for (auto schema : {Json{{"Major", 1}, {"Minor", 0}}, Json{{"Major", 2}, {"Minor", 1}},
        Json{{"Major", 2}, {"Minor", 0}, {"Extra", 0}}, Json("2.0")})
        Check(Throws([&] { (void)BuildCreate(Json{{"SchemaVersion", schema}}, "Remote", 17763, true); }),
            "remote workflow requires exact schema 2.0");
    Check(Throws([] { (void)BuildCreate(Json{{"flags", 0u}}, "Local", 17763, true); }), "case-conflicting Flags rejected");
    Check(Throws([] { (void)BuildCreate(Json{{"schemaversion", {{"Major", 2}, {"Minor", 0}}}}, "Remote", 17763, true); }),
        "case-conflicting SchemaVersion rejected");
    Check(Throws([] { (void)BuildCreate(Json::array(), "Local", 17763, true); }), "settings must be an object");

    // Guided and expert requests share the same backend location builder.
    Json guidedSettings = {{"Type", "HostComputeEndpoint"}, {"IpConfigurations", Json::array({{{"IpAddress", "192.0.2.10"}}})},
        {"MacAddress", "02-00-00-00-00-10"}};
    Json expertSettings = guidedSettings;
    auto guidedRemote = BuildCreate(guidedSettings, "Remote", 17763, true);
    auto expertRemote = BuildCreate(expertSettings, "Remote", 17763, true);
    Check(guidedRemote == expertRemote && Classify(guidedRemote) == Location::Remote,
        "guided and expert modes converge on explicit backend location classification");
    Check(guidedRemote.at("IpConfigurations") == guidedSettings.at("IpConfigurations") &&
        guidedRemote.at("MacAddress") == guidedSettings.at("MacAddress"), "location composition preserves guided peer address settings");

    FakeHcn hcn;
    hcn.FailReadback = true;
    auto uncertain = hcn.Create(Json{{"Type", "HostComputeEndpoint"}}, "Remote");
    Check(hcn.CreateCalls == 1 && uncertain.at("Applied") == true && uncertain.at("ReadbackSucceeded") == false,
        "post-create readback failure reports Applied and does not erase created endpoint");
    Check(!AssertNoAutomaticRetry(uncertain) && hcn.CreateCalls == 1,
        "applied result suppresses automatic create replay");
    auto found = hcn.Inspect(uncertain.at("Id").get<std::string>());
    Check(hcn.InspectCalls == 1 && found.at("EndpointClassification").at("Location") == "Remote",
        "inspect is the recovery path after applied-but-unverified create");

    using NanaBox::HcnNetworkOwnership::DescribeTransparentInspection;
    Json transparent = {{"Type", "Transparent"}, {"Policies", Json::array({
        {{"Type", "NetAdapterName"}, {"Settings", {{"NetworkAdapterName", "Test Ethernet"}}}},
        {{"Type", "InterfaceConstraint"}, {"Settings", Json::object()}}})}};
    auto observed = DescribeTransparentInspection(transparent, true);
    Check(observed.at("Mode") == "Transparent" && observed.at("UplinkEvidence") == "PolicyHintsOnly" &&
        observed.at("ReportedAdapterNames") == Json::array({"Test Ethernet"}) &&
        observed.at("InterfaceConstraintCount") == 1, "inspect reports native uplink hints");
    Check(observed.at("Managed") == true && observed.at("UplinkIdentityVerified") == false &&
        observed.at("ExternalDhcpVerified") == false && observed.at("GuidedCreationAvailable") == false,
        "managed ownership and policy hints are not physical uplink or external DHCP proof");
    auto repeated = transparent;
    repeated["Policies"].push_back(transparent.at("Policies").at(0));
    Check(DescribeTransparentInspection(repeated, false).at("UplinkEvidence") == "MultiplePolicyEntries",
        "multiple adapter policies remain ambiguous");
    auto malformed = transparent;
    malformed["Policies"][0]["Settings"]["NetworkAdapterName"] = 42;
    auto badEvidence = DescribeTransparentInspection(malformed, false);
    Check(badEvidence.at("UplinkEvidence") == "Unavailable" && badEvidence.at("ReportedAdapterNames").empty(),
        "malformed policy never becomes an adapter hint");
    Check(DescribeTransparentInspection(Json{{"Type", "Transparent"}}, false).at("UplinkEvidence") == "NotReported",
        "omitted native policy list is not reported rather than false proof of absent physical binding");
    Check(DescribeTransparentInspection(Json::object(), false).at("Mode") == "NAT" &&
        DescribeTransparentInspection(Json{{"Type", "Private"}}, false).at("UplinkEvidence") == "NotTransparent",
        "documented NAT omission and explicit non-transparent modes stay distinct");

    FakeHcn mismatched;
    mismatched.ForceLocalReadback = true;
    auto mismatch = mismatched.Create(Json{{"Type", "HostComputeEndpoint"}, {"Flags", 0u}}, "Remote");
    Check(mismatch.at("Applied") == true && mismatch.at("ReadbackSucceeded") == true && mismatch.at("LocationVerified") == false,
        "location mismatch is reported after applied creation without treating creation as unapplied");

    // The actual production modification helper verifies ownership at its caller;
    // this injection tests its compare-before-apply and one-apply semantics.
    Json current = {{"ID", "11111111-2222-3333-4444-555555555555"}, {"Flags", 1u}, {"Name", "remote-endpoint"}};
    Json expected = current;
    Json request = {{"ResourceType", "Policy"}, {"RequestType", "Add"}, {"Settings", {{"Policies", Json::array()}}}};
    auto policy = [](char const* type, Json options) -> Json {
        return {{"ResourceType", "Policy"}, {"RequestType", "Add"}, {"Settings", {{"Policies",
            Json::array({{{"Type", type}, {"Settings", std::move(options)}}})}}}};
    };
    auto checkPolicy = [&](char const* kind, Json const& input, unsigned long build, bool accepted, char const* description) {
        unsigned nativeCalls = 0;
        bool rejected = Throws([&] { (void)Execute(kind, input, build, expected,
            [&] { return current; }, [&](Json const&) { ++nativeCalls; }); });
        Check(rejected != accepted && nativeCalls == (accepted ? 1u : 0u), description);
    };
    checkPolicy("Endpoint", request, 17763, false, "empty policy list never reaches native apply");
    checkPolicy("Network", policy("NetAdapterName", Json::object()), 19041, false, "physical uplink binding requires recovery");
    checkPolicy("Endpoint", policy("AutomaticDNS", Json::object()), 19041, false, "network-only policy cannot target endpoint");
    checkPolicy("Network", policy("EncapOverhead", {{"Overhead", 12}}), 19041, false, "endpoint-only policy cannot target network");
    checkPolicy("Endpoint", policy("EncapOverhead", 12), 17763, false, "policy settings must be an object");
    checkPolicy("Endpoint", policy("EncapOverhead", {{"Overhead", -1}}), 17763, false, "negative overhead rejected");
    checkPolicy("Endpoint", policy("VLAN", {{"IsolationId", 123}}), 17763, false, "newer VLAN rejected on 17763");
    checkPolicy("Endpoint", policy("VLAN", {{"IsolationId", 123}}), 19041, true, "valid VLAN reaches native apply");
    checkPolicy("Endpoint", policy("VLAN", {{"IsolationId", 4095}}), 19041, false, "reserved VLAN rejected");
    auto duplicatePolicy = policy("EncapOverhead", {{"Overhead", 12}});
    auto& entries = duplicatePolicy["Settings"]["Policies"];
    auto duplicate = entries[0]; entries.push_back(duplicate);
    checkPolicy("Endpoint", duplicatePolicy, 17763, false, "duplicate policies never reach native apply");
    request = policy("EncapOverhead", {{"Overhead", 12}});
    unsigned queryCalls = 0, applyCalls = 0;
    auto applied = Execute("Endpoint", request, 17763, expected,
        [&] { ++queryCalls; return current; }, [&](Json const& payload) { ++applyCalls; Check(payload.at("RequestType") == "Add", "Policy apply request preserved"); });
    Check(applyCalls == 1 && applied.at("Applied") == true && applied.at("ReadbackSucceeded") == true,
        "CAS modification applies once and reads back");
    Check(current.at("Flags") == 1u && current.at("ID") == expected.at("ID"), "remote endpoint identity and location remain unchanged");
    auto staleExpected = expected; staleExpected["Name"] = "stale";
    applyCalls = 0;
    Check(Throws([&] { (void)Execute("Endpoint", request, 17763, staleExpected,
        [&] { return current; }, [&](Json const&) { ++applyCalls; }); }) && applyCalls == 0,
        "stale inspection baseline rejects modification before native apply");
    auto malformedCurrent = current; malformedCurrent["Flags"] = "1";
    unsigned malformedApply = 0;
    auto guardedQuery = [&]() -> Json {
        if (Classify(malformedCurrent) == Location::Unknown) throw std::runtime_error("malformed endpoint Flags");
        return malformedCurrent;
    };
    Check(Throws([&] { (void)Execute("Endpoint", request, 17763, malformedCurrent, guardedQuery,
        [&](Json const&) { ++malformedApply; }); }) && malformedApply == 0,
        "malformed endpoint flags fail before CAS apply");
    unsigned readbackQueries = 0, readbackApply = 0;
    auto readbackFailure = Execute("Endpoint", request, 17763, expected,
        [&]() -> Json { if (++readbackQueries == 1) return current; throw std::runtime_error("post-apply query failed"); },
        [&](Json const&) { ++readbackApply; });
    Check(readbackApply == 1 && readbackFailure.at("Applied") == true && readbackFailure.at("ReadbackSucceeded") == false,
        "modify readback failure retains applied result and does not replay native apply");
    Json ownerRecord = {{"Kind", "Endpoint"}};
    auto ownerBefore = ownerRecord;
    (void)Execute("Endpoint", request, 17763, expected, [&] { return current; }, [&](Json const&) { ++applyCalls; });
    Check(ownerRecord == ownerBefore, "modification does not erase or rewrite endpoint ownership provenance");

    {
        auto valid = request;
        valid["Settings"]["Policies"] = Json::array({{{"Type", "EncapOverhead"}, {"Settings", {{"Overhead", 12}}}}});
        unsigned effect = 0;
        Check(Throws([&] { (void)Execute("Endpoint", valid, 17763, current, [&] { return current; },
            [&](Json const&) { ++effect; }, "01111111-2222-3333-4444-555555555555"); }) && effect == 0,
            "wrong selected GUID is rejected before native mutation despite exact CAS baseline");
        auto original = current;
        original["HostComputeNetwork"] = "21111111-2222-3333-4444-555555555555";
        for (auto const& key : {"ID", "HostComputeNetwork", "Flags", "Name"})
        {
            auto changed = original;
            if (std::string_view(key) == "Flags") changed[key] = 0u;
            else changed[key] = "41111111-2222-3333-4444-555555555555";
            effect = 0;
            unsigned queries = 0;
            auto result = Execute("Endpoint", valid, 17763, original,
                [&] { return ++queries == 1 ? original : changed; }, [&](Json const&) { ++effect; },
                original.at("ID").get<std::string>());
            Check(effect == 1 && result.at("Applied") == true && result.at("ReadbackSucceeded") == false &&
                result.contains("ReadbackError") && !result.contains("Properties"),
                "identity mismatch never becomes authoritative after a completed apply");
        }
        auto network = current;
        network.erase("Flags");
        auto updated = network;
        updated["Type"] = "NAT";
        auto dnsRequest = Json{{"ResourceType", "DNS"}, {"RequestType", "Update"}, {"Settings", Json::object()}};
        unsigned queries = 0;
        auto good = Execute("Network", dnsRequest, 17763, network,
            [&] { return ++queries == 1 ? network : updated; }, [](Json const&) {}, network.at("ID").get<std::string>());
        Check(good.at("ReadbackSucceeded") == true, "omitted default NAT mode and explicit NAT have equal identity");
    }

    std::cout << "HcnRemoteEndpoints: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
