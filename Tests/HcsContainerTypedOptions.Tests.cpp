// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcsContainerTypedOptions.h"
#include "../NanaBox/HcsContainerEndpointLeases.h"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace {
using namespace NanaBox::ContainerOptions;
constexpr char Ns[] = "d681c332-9f37-4e23-8d52-68b14906ef01";
constexpr char Endpoint[] = "ea050bd8-b7c6-4a41-9c42-9c6ac6dad001";
constexpr char Endpoint2[] = "ea050bd8-b7c6-4a41-9c42-9c6ac6dad002";
constexpr char NetworkId[] = "147968b8-7034-4213-bd72-84e334fa1001";
constexpr char Consumer[] = "fc668e38-ced1-43b4-9956-a30992f11001";
constexpr char Consumer2[] = "fc668e38-ced1-43b4-9956-a30992f11002";
constexpr char ContainerReceipt[] = "fc668e38-ced1-43b4-9956-a30992f11003";
constexpr char Owner[] = "S-1-5-21-1001";
unsigned Checks = 0, Failures = 0;

void Check(bool pass, char const* name) {
    ++Checks;
    if (!pass) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
}
template<class F> bool Throws(F&& f) {
    try { f(); return false; } catch (...) { return true; }
}
template<class F> bool Error(F&& f, std::string const& expected) {
    try { f(); return false; }
    catch (std::exception const& e) { return e.what() == expected; }
    catch (...) { return false; }
}

Json Base() {
    return {{"Processor", {{"Mode", "Default"}, {"Value", 0}}},
        {"Networking", nullptr}, {"HvSocket", nullptr}};
}
Json NetworkOptions(Json endpoints = Json::array({Endpoint}), std::string ns = Ns) {
    auto value = Base();
    value["Networking"] = {{"NamespaceId", ns}, {"EndpointIds", std::move(endpoints)},
        {"DnsSearchList", Json::array({"example.test", "corp.example.test"})},
        {"AllowUnqualifiedDnsQuery", false}};
    return value;
}
Json SocketOptions(std::string profile = "SystemOnly", bool direct = false) {
    auto value = Base();
    value["HvSocket"] = {{"AclProfile", std::move(profile)},
        {"ServiceIds", Json::array({Endpoint})}, {"EnablePowerShellDirect", direct}};
    return value;
}
Json HostNamespace(Json resources = Json::array({Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint}}}}}),
    std::string type = "Host") {
    return {{"ID", Ns}, {"Type", std::move(type)}, {"Resources", std::move(resources)}};
}
Json NativeEndpoint(std::string id = Endpoint, std::string ns = Ns, std::string network = NetworkId,
    std::string owner = "NanaBox.ResourceManager", std::string mac = "00-15-5d-00-01-0a") {
    return {{"ID", std::move(id)}, {"HostComputeNetwork", std::move(network)},
        {"HostComputeNamespace", std::move(ns)}, {"MacAddress", std::move(mac)},
        {"Owner", std::move(owner)}};
}
Networking RequiredNetwork() {
    auto parsed = Parse(NetworkOptions());
    return *parsed.Network;
}

void CpuAndSupport() {
    auto countJson = Base(); countJson["Processor"] = {{"Mode", "Count"}, {"Value", 4}};
    auto count = Parse(countJson); auto native = Native(count);
    Check(count.Cpu.Mode == CpuMode::Count && count.Cpu.Value == 4 &&
        native.at("Processor").size() == 1 && native.at("Processor").at("Count") == 4 &&
        !native.at("Processor").contains("Maximum") && !native.at("Processor").contains("Weight"),
        "CPU Count mode emits only the Count native property");
    Check(Parse(Describe(count)).Cpu.Mode == CpuMode::Count && Parse(Describe(count)).Cpu.Value == 4,
        "typed CPU description round trips");

    auto maximumJson = Base(); maximumJson["Processor"] = {{"Mode", "Maximum"}, {"Value", 10000}};
    auto maximumNative = Native(Parse(maximumJson));
    Check(maximumNative.at("Processor").size() == 1 && maximumNative.at("Processor").at("Maximum") == 10000,
        "CPU Maximum emits one bounded native value");
    auto weightJson = Base(); weightJson["Processor"] = {{"Mode", "Weight"}, {"Value", 0}};
    auto weightNative = Native(Parse(weightJson));
    Check(weightNative.at("Processor").size() == 1 && weightNative.at("Processor").at("Weight") == 0,
        "CPU Weight accepts its zero boundary and emits only Weight");

    auto bad = Base(); bad["Processor"] = {{"Mode", "Count"}, {"Value", 0}};
    Check(Throws([&] { (void)Parse(bad); }), "CPU Count rejects zero");
    bad["Processor"]["Value"] = 65536;
    Check(Throws([&] { (void)Parse(bad); }), "CPU Count rejects values above the typed bound");
    bad["Processor"] = {{"Mode", "Maximum"}, {"Value", 10001}};
    Check(Throws([&] { (void)Parse(bad); }), "CPU Maximum rejects values above 10000");
    bad["Processor"] = {{"Mode", "Weight"}, {"Value", -1}};
    Check(Throws([&] { (void)Parse(bad); }), "CPU Weight rejects negative values");
    bad["Processor"] = {{"Mode", "Default"}, {"Value", 1}};
    Check(Throws([&] { (void)Parse(bad); }), "Default CPU mode rejects an attached value");
    bad["Processor"] = {{"Mode", "Default"}, {"Value", 0}, {"Count", 4}};
    Check(Throws([&] { (void)Parse(bad); }), "processor schema rejects extra competing mode fields");

    Support supported{true, true, true, 17763, 8};
    RequireSupported(count, supported);
    Check(true, "verified schema 2.1 scoped host accepts supported CPU count");
    auto tooManyCores = supported; tooManyCores.LogicalProcessors = 3;
    Check(Throws([&] { RequireSupported(count, tooManyCores); }), "CPU count is bounded by verified host logical processors");
    auto unsupported = supported; unsupported.BasicQueryVerified = false;
    Check(Throws([&] { RequireSupported(count, unsupported); }), "missing basic query evidence closes schema gate");
    unsupported = supported; unsupported.Schema21 = false;
    Check(Throws([&] { RequireSupported(count, unsupported); }), "schema below 2.1 closes feature gate");
    unsupported = supported; unsupported.ScopedApi = false;
    Check(Throws([&] { RequireSupported(count, unsupported); }), "missing scoped native API closes feature gate");
    unsupported = supported; unsupported.Build = 17762;
    Check(Throws([&] { RequireSupported(count, unsupported); }), "pre-17763 build closes feature gate");
    auto defaults = Parse(Base());
    RequireSupported(defaults, Support{});
    Check(true, "unconfigured default options remain usable without optional host capability");
}

void NetworkingAndSocket() {
    auto network = Parse(NetworkOptions());
    auto native = Native(network);
    auto const& host = native.at("Networking");
    Check(network.Network.has_value() && host.at("Namespace") == Ns &&
        host.at("NetworkAdapters") == Json::array({Endpoint}) &&
        host.at("AllowUnqualifiedDnsQuery") == false &&
        host.at("DnsSearchList") == "example.test,corp.example.test",
        "network options map to namespace, explicit endpoints and typed DNS fields");
    Check(!native.contains("HvSocket"), "network-only request does not create socket options");

    auto malformed = NetworkOptions(Json::array({Endpoint, Endpoint}));
    Check(Throws([&] { (void)Parse(malformed); }), "duplicate endpoint GUIDs are rejected");
    malformed = NetworkOptions(Json::array({Endpoint}), "00000000-0000-0000-0000-000000000000");
    Check(Throws([&] { (void)Parse(malformed); }), "zero namespace GUID is rejected");
    malformed = NetworkOptions(); malformed["Networking"]["DnsSearchList"] = Json::array({"Corp.Example", "corp.example"});
    Check(Throws([&] { (void)Parse(malformed); }), "DNS suffix duplicates are case-insensitive");
    malformed = NetworkOptions(); malformed["Networking"]["DnsSearchList"] = Json::array({"bad_suffix"});
    Check(Throws([&] { (void)Parse(malformed); }), "DNS suffix rejects non-ASCII hostname punctuation");
    malformed = NetworkOptions(); malformed["Networking"]["ArbitrarySddl"] = "D:(A;;GA;;;WD)";
    Check(Throws([&] { (void)Parse(malformed); }), "network schema rejects arbitrary security descriptor fields");

    auto systemSocket = Parse(SocketOptions()); auto systemNative = Native(systemSocket);
    auto const& systemConfig = systemNative.at("HvSocket").at("Config");
    auto const& systemService = systemConfig.at("ServiceTable").at(Endpoint);
    Check(systemConfig.at("DefaultBindSecurityDescriptor") == "D:P(A;;GA;;;SY)" &&
        systemConfig.at("DefaultConnectSecurityDescriptor") == "D:P(A;;GA;;;SY)" &&
        systemService.at("BindSecurityDescriptor") == "D:P(A;;GA;;;SY)" &&
        systemService.at("ConnectSecurityDescriptor") == "D:P(A;;GA;;;SY)" &&
        systemService.at("AllowWildcardBinds") == false,
        "SystemOnly profile emits fixed SYSTEM-only SDDL and disables wildcard binds");

    auto adminSocket = Parse(SocketOptions("AdministratorsAndSystem", true));
    auto adminConfig = Native(adminSocket).at("HvSocket").at("Config");
    Check(adminConfig.at("DefaultBindSecurityDescriptor") == "D:P(A;;GA;;;SY)(A;;GA;;;BA)" &&
        adminConfig.at("DefaultConnectSecurityDescriptor") == "D:P(A;;GA;;;SY)(A;;GA;;;BA)" &&
        Native(adminSocket).at("HvSocket").at("EnablePowerShellDirect") == true,
        "explicit admin socket profile uses only the fixed SYSTEM and Administrators SDDL");
    Check(Throws([&] { (void)Parse(SocketOptions("SystemOnly", true)); }),
        "PowerShell Direct requires the explicit administrator ACL preset");
    Check(Throws([&] { (void)Parse(SocketOptions("WorldWritable")); }), "unknown socket ACL profile rejected");
    auto badSocket = SocketOptions(); badSocket["HvSocket"]["ServiceIds"] = Json::array({"not-a-guid"});
    Check(Throws([&] { (void)Parse(badSocket); }), "socket service IDs must be GUIDs");
    badSocket = SocketOptions(); badSocket["HvSocket"]["BindSecurityDescriptor"] = "D:(A;;GA;;;WD)";
    Check(Throws([&] { (void)Parse(badSocket); }), "socket schema rejects caller-supplied SDDL");
    badSocket = SocketOptions(); badSocket["HvSocket"]["EnablePowerShellDirect"] = "true";
    Check(Throws([&] { (void)Parse(badSocket); }), "socket schema requires a boolean PowerShell Direct flag");
}

struct FakeEndpointEffects final : EndpointEffects {
    EndpointCatalog catalog;
    Json namespaceProperties = HostNamespace();
    std::map<std::string, Json> endpointProperties{{Endpoint, NativeEndpoint()}};
    std::set<std::string> registeredNamespaces{Ns}, registeredEndpoints{Endpoint};
    std::set<std::string> ownedNetworks{NetworkId};
    int namespaceQueries = 0, endpointQueries = 0, saves = 0;

    EndpointCatalog ReadLocked() override { return catalog; }
    void SaveLocked(EndpointCatalog const& value) override { ++saves; catalog = ParseEndpointCatalog(Describe(value)); }
    bool Registered(std::string const& kind, std::string const& id) override {
        return kind == "Namespace" ? registeredNamespaces.contains(id) :
            kind == "Endpoint" && registeredEndpoints.contains(id);
    }
    Json QueryNamespace(std::string const&) override { ++namespaceQueries; return namespaceProperties; }
    Json QueryEndpoint(std::string const& id) override { ++endpointQueries; return endpointProperties.at(id); }
    bool NetworkOwned(std::string const& id) override { return ownedNetworks.contains(id); }
};

void EndpointOwnership() {
    auto network = RequiredNetwork();
    FakeEndpointEffects effects;
    auto lease = PrepareLease(effects, network, Consumer, Owner);
    Check(lease.ConsumerId == Consumer && lease.NamespaceId == Ns && lease.Endpoints.size() == 1 &&
        lease.Endpoints[0].Id == Endpoint && lease.Endpoints[0].NetworkId == NetworkId &&
        lease.Endpoints[0].MacAddress == "00-15-5D-00-01-0A" &&
        effects.namespaceQueries == 1 && effects.endpointQueries == 1,
        "lease preparation proves registered host namespace, full endpoint and owned network witness");

    auto unregistered = effects; unregistered.registeredNamespaces.clear();
    unregistered.namespaceQueries = unregistered.endpointQueries = 0;
    Check(Throws([&] { (void)PrepareLease(unregistered, network, Consumer, Owner); }) &&
        unregistered.namespaceQueries == 0 && unregistered.endpointQueries == 0,
        "unregistered namespace fails before native inventory lookup");
    auto wrongType = effects; wrongType.namespaceProperties["Type"] = "Private";
    wrongType.namespaceQueries = wrongType.endpointQueries = 0;
    Check(Throws([&] { (void)PrepareLease(wrongType, network, Consumer, Owner); }) &&
        wrongType.endpointQueries == 0, "non-Host namespace is rejected before endpoint observation");

    auto incomplete = effects; incomplete.namespaceProperties = HostNamespace(Json::array({
        Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint}}}},
        Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint2}}}}}));
    incomplete.namespaceQueries = incomplete.endpointQueries = 0;
    Check(Throws([&] { (void)PrepareLease(incomplete, network, Consumer, Owner); }) &&
        incomplete.endpointQueries == 0, "selected endpoints must equal complete namespace membership");
    auto duplicateMembers = effects; duplicateMembers.namespaceProperties = HostNamespace(Json::array({
        Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint}}}},
        Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint}}}}}));
    Check(Throws([&] { (void)PrepareLease(duplicateMembers, network, Consumer, Owner); }),
        "duplicate endpoint membership is rejected");

    auto unknownMember = effects; unknownMember.namespaceProperties = HostNamespace(Json::array({
        Json{{"Type", "Endpoint"}, {"Data", {{"ID", Endpoint}}}},
        Json{{"Type", "Container"}, {"Data", {{"ID", ContainerReceipt}}}}}));
    Check(Throws([&] { (void)PrepareLease(unknownMember, network, Consumer, Owner); }),
        "unknown namespace container consumer fails closed without provider receipt");
    auto exactReceipt = PrepareLease(unknownMember, network, Consumer, Owner, {ContainerReceipt});
    Check(exactReceipt.Endpoints.size() == 1,
        "only an exact allowed-container receipt ID permits known namespace membership");
    Check(Throws([&] { (void)PrepareLease(unknownMember, network, Consumer, Owner, {Consumer2}); }),
        "unrelated container ID cannot stand in for the namespace receipt");

    auto unregisteredEndpoint = effects; unregisteredEndpoint.registeredEndpoints.clear();
    Check(Throws([&] { (void)PrepareLease(unregisteredEndpoint, network, Consumer, Owner); }),
        "unregistered endpoint rejected");
    auto foreignOwner = effects; foreignOwner.endpointProperties[Endpoint] = NativeEndpoint(Endpoint, Ns, NetworkId, "OtherOwner");
    Check(Throws([&] { (void)PrepareLease(foreignOwner, network, Consumer, Owner); }),
        "endpoint without exact ResourceManager owner is rejected");
    auto changedNamespace = effects; changedNamespace.endpointProperties[Endpoint] = NativeEndpoint(Endpoint, Endpoint2);
    Check(Throws([&] { (void)PrepareLease(changedNamespace, network, Consumer, Owner); }),
        "endpoint namespace association must match selected host namespace");
    auto foreignNetwork = effects; foreignNetwork.ownedNetworks.clear();
    Check(Throws([&] { (void)PrepareLease(foreignNetwork, network, Consumer, Owner); }),
        "endpoint on an unowned persistent network is rejected");
    auto badMac = effects; badMac.endpointProperties[Endpoint] = NativeEndpoint(Endpoint, Ns, NetworkId,
        "NanaBox.ResourceManager", "00-15-5D-00-01-ZZ");
    Check(Throws([&] { (void)PrepareLease(badMac, network, Consumer, Owner); }),
        "malformed endpoint MAC witness is rejected");
}

void EndpointCatalogAndLeaseChecks() {
    auto network = RequiredNetwork(); FakeEndpointEffects effects;
    auto lease = PrepareLease(effects, network, Consumer, Owner);
    EndpointCatalog catalog{7, {lease}};
    auto round = ParseEndpointCatalog(Describe(catalog));
    Check(round.Revision == 7 && round.Leases.size() == 1 &&
        round.Leases[0].Endpoints[0].MacAddress == lease.Endpoints[0].MacAddress,
        "endpoint lease catalog round trips canonical identity witnesses");

    auto duplicate = catalog; duplicate.Leases.push_back(EndpointLease{Consumer2, Owner, Ns, lease.Endpoints});
    Check(Throws([&] { (void)ParseEndpointCatalog(Describe(duplicate)); }),
        "lease catalog rejects namespace sharing across containers");
    duplicate = catalog; duplicate.Leases.push_back(EndpointLease{Consumer2, Owner, "d681c332-9f37-4e23-8d52-68b14906ef02", lease.Endpoints});
    Check(Throws([&] { (void)ParseEndpointCatalog(Describe(duplicate)); }),
        "lease catalog rejects endpoint sharing across namespaces or consumers");

    auto changed = lease; changed.Endpoints[0].MacAddress = "00-15-5D-00-01-0B";
    effects.catalog = catalog;
    RequireLease(effects, network, Consumer, Owner);
    Check(true, "RequireLease compares fresh endpoint witness with the owned durable lease");
    effects.catalog.Leases[0].Endpoints[0] = changed.Endpoints[0];
    Check(Throws([&] { RequireLease(effects, network, Consumer, Owner); }),
        "endpoint witness drift requires explicit lease recovery");

    auto replace = EndpointCatalog{};
    ReplaceLease(replace, Consumer, Owner, lease);
    Check(replace.Revision == 1 && replace.Leases.size() == 1,
        "ReplaceLease creates a validated revisioned lease");
    Check(Throws([&] { ReplaceLease(replace, Consumer, "S-1-5-21-9999", std::nullopt); }) &&
        replace.Revision == 1 && replace.Leases.size() == 1,
        "foreign owner cannot delete an endpoint lease");
    RequireResourceUnleased(replace, "Endpoint", Endpoint2);
    Check(true, "unrelated endpoint is not blocked by a different lease");
    Check(Throws([&] { RequireResourceUnleased(replace, "Endpoint", Endpoint); }) &&
        Throws([&] { RequireResourceUnleased(replace, "Network", NetworkId); }) &&
        Throws([&] { RequireResourceUnleased(replace, "Namespace", Ns); }),
        "endpoint, parent network and namespace deletion are fenced by active lease");
    ReplaceLease(replace, Consumer, Owner, std::nullopt);
    Check(replace.Revision == 2 && replace.Leases.empty(),
        "owner can release its lease with a new durable catalog revision");

    auto noncanonicalLease = lease;
    auto uppercase = [](std::string& value) {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    };
    uppercase(noncanonicalLease.NamespaceId);
    uppercase(noncanonicalLease.Endpoints[0].Id);
    uppercase(noncanonicalLease.Endpoints[0].NetworkId);
    uppercase(noncanonicalLease.Endpoints[0].NamespaceId);
    std::transform(noncanonicalLease.Endpoints[0].MacAddress.begin(), noncanonicalLease.Endpoints[0].MacAddress.end(),
        noncanonicalLease.Endpoints[0].MacAddress.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    EndpointCatalog noncanonicalCatalog;
    ReplaceLease(noncanonicalCatalog, Consumer, Owner, noncanonicalLease);
    Check(noncanonicalCatalog.Leases[0].NamespaceId == Ns &&
        noncanonicalCatalog.Leases[0].Endpoints[0].Id == Endpoint &&
        noncanonicalCatalog.Leases[0].Endpoints[0].NetworkId == NetworkId &&
        noncanonicalCatalog.Leases[0].Endpoints[0].NamespaceId == Ns &&
        noncanonicalCatalog.Leases[0].Endpoints[0].MacAddress == "00-15-5D-00-01-0A",
        "ReplaceLease publishes the canonical identity validated by the catalog parser");
    Check(Throws([&] { RequireResourceUnleased(noncanonicalCatalog, "Endpoint", Endpoint); }),
        "canonicalization prevents an uppercase lease identity from bypassing the deletion fence");
    Check(Throws([&] { RequireResourceUnleased(noncanonicalCatalog, "Namespace", Ns); }),
        "canonicalization prevents an uppercase namespace lease from bypassing its deletion fence");
    Check(Throws([&] { RequireResourceUnleased(noncanonicalCatalog, "Network", NetworkId); }),
        "canonicalization prevents an uppercase network lease from bypassing its deletion fence");
}
}

int main() {
    CpuAndSupport(); NetworkingAndSocket(); EndpointOwnership(); EndpointCatalogAndLeaseChecks();
    std::cout << "Container typed options pure checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
