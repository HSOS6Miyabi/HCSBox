// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define NOMINMAX
#include <Windows.h>
#include "HcsContainerManagement.h"
#include <iostream>
#include <stdexcept>

using NanaBox::HcsContainers::Catalog;
using NanaBox::HcsContainers::HcsContainerConfiguration;
using LayerCatalog = NanaBox::HcsLayers::Catalog;
using Json = nlohmann::json;

namespace
{
constexpr char const* namespaceId = "11111111-1111-4111-8111-111111111111";
constexpr char const* parentId = "22222222-2222-4222-8222-222222222222";
constexpr char const* writableId = "33333333-3333-4333-8333-333333333333";
constexpr char const* owner = "S-1-5-18";

void Check(bool value, char const* message)
{ if (!value) throw std::runtime_error(message); }

template<class Fn> void Reject(Fn&& action, char const* message)
{
    bool rejected = false;
    try { action(); } catch (...) { rejected = true; }
    Check(rejected, message);
}

Json Config()
{
    return {{"NamespaceId", namespaceId}, {"LayerIds", Json::array({parentId})},
            {"WritableLayerId", writableId}, {"MemoryMB", 1024}};
}

void ConfigurationIsTypedAndScoped()
{
    auto parsed = HcsContainerConfiguration::Parse(Config());
    Check(parsed.NamespaceId == namespaceId, "namespace scope changed");
    Check(parsed.Resources() == std::vector<std::string>{parentId, writableId}, "resource order changed");
    Check(parsed.Describe() == Config(), "configuration round trip changed");

    auto extra = Config(); extra["HostPath"] = "C:\\";
    Reject([&] { (void)HcsContainerConfiguration::Parse(extra); }, "arbitrary host path was accepted");
    auto dup = Config(); dup["LayerIds"] = Json::array({parentId, parentId});
    Reject([&] { (void)HcsContainerConfiguration::Parse(dup); }, "duplicate immutable layer was accepted");
    auto alias = Config(); alias["WritableLayerId"] = parentId;
    Reject([&] { (void)HcsContainerConfiguration::Parse(alias); }, "writable layer alias was accepted");
    auto noParents = Config(); noParents["LayerIds"] = Json::array();
    Reject([&] { (void)HcsContainerConfiguration::Parse(noParents); }, "empty layer chain was accepted");
    auto lowMemory = Config(); lowMemory["MemoryMB"] = 63;
    Reject([&] { (void)HcsContainerConfiguration::Parse(lowMemory); }, "memory below bound was accepted");
    auto path = Config(); path["LayerIds"] = Json::array({"C:\\layer"});
    Reject([&] { (void)HcsContainerConfiguration::Parse(path); }, "path was accepted as a managed layer ID");
    auto global = Config(); global["NamespaceId"] = "";
    Reject([&] { (void)HcsContainerConfiguration::Parse(global); }, "unscoped identity was accepted");

    auto nullLayers = Config(); nullLayers["LayerIds"] = nullptr;
    Reject([&] { (void)HcsContainerConfiguration::Parse(nullLayers); }, "null layer list was accepted");
    auto boolMemory = Config(); boolMemory["MemoryMB"] = true;
    Reject([&] { (void)HcsContainerConfiguration::Parse(boolMemory); }, "Boolean memory size was accepted as an integer");
    auto nullMemory = Config(); nullMemory["MemoryMB"] = nullptr;
    Reject([&] { (void)HcsContainerConfiguration::Parse(nullMemory); }, "null memory size was accepted");
    auto fractionalMemory = Config(); fractionalMemory["MemoryMB"] = 1024.5;
    Reject([&] { (void)HcsContainerConfiguration::Parse(fractionalMemory); }, "fractional memory size was accepted");
    auto overflowMemory = Config(); overflowMemory["MemoryMB"] = Json::parse("18446744073709551616");
    Reject([&] { (void)HcsContainerConfiguration::Parse(overflowMemory); }, "uint64-overflow memory size was accepted");
}

void CatalogBindsOwnerEpochAndVisibility()
{
    Catalog catalog;
    auto& created = catalog.Register(HcsContainerConfiguration::Parse(Config()), owner);
    auto id = created.at("Id").get<std::string>();
    auto epoch = created.at("Epoch").get<std::string>();
    Check(catalog.Visible(owner).at("Containers").size() == 1, "owner could not list registration");
    Check(catalog.Visible("S-1-5-21-1").at("Containers").empty(), "other SID could see registration");
    Check(catalog.Find(id, owner, epoch).at("KernelId") == created.at("KernelId"), "exact owner/epoch lookup failed");
    Reject([&] { (void)catalog.Find(id, "S-1-5-21-1", epoch); }, "foreign owner lookup succeeded");
    Reject([&] { (void)catalog.Find(id, owner, "44444444-4444-4444-8444-444444444444"); }, "stale epoch lookup succeeded");
    auto before = catalog.Revision();
    Reject([&] { catalog.RequireRevision(before - 1); }, "stale catalog revision accepted");
    catalog.RequireRevision(before);
}

void IntentJournalRetainsNonceAndUncertainOutcome()
{
    Catalog catalog;
    auto& item = catalog.Register(HcsContainerConfiguration::Parse(Config()), owner);
    auto nonce = catalog.Begin(item, "Create");
    Check(item.at("Phase") == "Pending", "intent was not marked pending");
    Check(item.at("Journal").back().at("Action") == "Create", "intent action was not retained");
    auto beforeWrongNonce = item;
    Reject([&] { catalog.Complete(item, "55555555-5555-4555-8555-555555555555", E_FAIL, "Created"); },
           "completion with a different intent nonce succeeded");
    Check(item == beforeWrongNonce, "rejected completion mutated the journal");
    catalog.Complete(item, nonce, E_FAIL, "Created");
    Check(item.at("Phase") == "Uncertain", "failed native operation was not retained as uncertain");
    Check(item.at("Journal").back().at("Phase") == "Uncertain", "failed intent was not retained");
    Check(item.at("Journal").back().at("OperationId") == nonce, "failure discarded operation nonce");
    auto recover = catalog.Begin(item, "Recover");
    catalog.Complete(item, recover, S_OK, "Created");
    Check(item.at("Phase") == "Created", "explicit reconciliation did not publish observed phase");
    Check(item.at("Journal").size() == 2, "recovery discarded earlier intent history");
    Check(NanaBox::HcsContainers::LastIntent(item) == "Create", "recovery lost the original operation intent");
}

void CatalogRejectsMalformedScopeAndIntent()
{
    Catalog catalog;
    auto& item = catalog.Register(HcsContainerConfiguration::Parse(Config()), owner);
    auto snapshot = Json{{"Version", 1}, {"Revision", catalog.Revision()}, {"Containers", Json::array({item})}};
    auto badType = snapshot; badType["Containers"][0]["Configuration"]["NamespaceId"] = "global";
    Reject([&] { Catalog::Validate(badType); }, "non-GUID namespace passed catalog validation");
    auto badAction = snapshot;
    badAction["Containers"][0]["Journal"] = Json::array({{{"OperationId", "44444444-4444-4444-8444-444444444444"},
        {"Action", "Shell"}, {"Epoch", item.at("Epoch")}, {"Phase", "Pending"}, {"HResult", 0}}});
    Reject([&] { Catalog::Validate(badAction); }, "unknown recovery intent passed catalog validation");
    auto badSid = snapshot; badSid["Containers"][0]["OwnerSid"] = "not-a-sid";
    Reject([&] { Catalog::Validate(badSid); }, "malformed owner SID passed catalog validation");
}

void TypedRequestShapesRejectExtrasAndMissingFields()
{
    auto list = Json{{"Version", 1}, {"Action", "HcsContainerList"}};
    NanaBox::HcsContainers::Fields(list, {"Version", "Action"});
    auto registration = Json{{"Version", 1}, {"Action", "HcsContainerRegister"},
        {"ExpectedRevision", 0}, {"Configuration", Config()}, {"Confirmed", true}};
    NanaBox::HcsContainers::Fields(registration,
        {"Version", "Action", "ExpectedRevision", "Configuration", "Confirmed"});
    auto extra = registration; extra["OwnerSid"] = owner;
    Reject([&] { NanaBox::HcsContainers::Fields(extra,
        {"Version", "Action", "ExpectedRevision", "Configuration", "Confirmed"}); },
        "caller-supplied owner SID passed the typed CLI field contract");
    auto missingEpoch = Json{{"Version", 1}, {"Action", "HcsContainerStart"},
        {"Id", "44444444-4444-4444-8444-444444444444"}, {"ExpectedRevision", 1}, {"Confirmed", true}};
    Reject([&] { NanaBox::HcsContainers::Fields(missingEpoch,
        {"Version", "Action", "Id", "ExpectedEpoch", "ExpectedRevision", "Confirmed"}); },
        "lifecycle request without expected epoch passed the typed CLI field contract");
    auto arbitraryHcs = registration; arbitraryHcs["AdditionalHcsSettings"] = Json::object();
    Reject([&] { NanaBox::HcsContainers::Fields(arbitraryHcs,
        {"Version", "Action", "ExpectedRevision", "Configuration", "Confirmed"}); },
        "arbitrary HCS JSON passed the typed CLI field contract");
    Check(NanaBox::HcsContainers::Confirmed(registration), "explicit confirmation was not recognized");
    auto falseConfirmation = registration; falseConfirmation["Confirmed"] = false;
    Check(!NanaBox::HcsContainers::Confirmed(falseConfirmation), "false confirmation was treated as consent");
    auto stringConfirmation = registration; stringConfirmation["Confirmed"] = "true";
    Check(!NanaBox::HcsContainers::Confirmed(stringConfirmation), "string confirmation was treated as consent");
    for (auto badVersion : {Json(nullptr), Json(true), Json("1"), Json::parse("18446744073709551616")})
    {
        auto bad = registration; bad["Version"] = badVersion;
        Reject([&] { (void)NanaBox::HcsLayers::Unsigned(bad.at("Version")); },
            "null/Boolean/string/overflow request version was accepted as unsigned");
    }
    auto extraNull = registration; extraNull["Unexpected"] = nullptr;
    Reject([&] { NanaBox::HcsContainers::Fields(extraNull,
        {"Version", "Action", "ExpectedRevision", "Configuration", "Confirmed"}); },
        "unknown null-valued request field was accepted");
    auto nullConfiguration = Config();
    nullConfiguration["LayerIds"] = Json::array({nullptr});
    Reject([&] { (void)HcsContainerConfiguration::Parse(nullConfiguration); }, "null layer identifier was accepted");
}

void ContainerReferencesRequireDetachedWritableLayer()
{
    constexpr char const* consumer = "66666666-6666-4666-8666-666666666666";
    auto layer = [](char const* phase, char const* operation, Json refs, std::uint32_t lastResult = 0)
    {
        return Json{{"Id", writableId}, {"Kind", "Writable"}, {"Parents", Json::array()},
            {"References", std::move(refs)}, {"Phase", phase}, {"Operation", operation},
            {"OperationId", "44444444-4444-4444-8444-444444444444"}, {"LastHResult", lastResult}};
    };
    LayerCatalog attached({{"Version", 1}, {"Revision", 7},
        {"Layers", Json::array({layer("Ready", "AttachStorageFilter", Json::array({parentId}))})}});
    auto attachedBefore = attached.Snapshot();
    Reject([&] { attached.Reference(writableId, consumer, true, 7); },
        "container acquired a writable layer with an active storage filter");
    Reject([&] { attached.Reference(writableId, parentId, false, 7); },
        "generic release removed an active filter owner");
    Check(attached.Snapshot() == attachedBefore, "active-filter reference rejection mutated catalog");

    LayerCatalog detached({{"Version", 1}, {"Revision", 7},
        {"Layers", Json::array({layer("Ready", "DetachStorageFilter", Json::array())})}});
    detached.Reference(writableId, consumer, true, 7);
    Check(detached.Snapshot().at("Layers").at(0).at("References") == Json::array({consumer}),
        "container lease could not acquire successfully detached writable layer");
    detached.Reference(writableId, consumer, false, 8);
    Check(detached.Snapshot().at("Layers").at(0).at("References").empty(),
        "container lease could not release detached writable layer");

    LayerCatalog uncertain({{"Version", 1}, {"Revision", 7},
        {"Layers", Json::array({layer("Uncertain", "AttachStorageFilter", Json::array({parentId}),
            static_cast<std::uint32_t>(E_FAIL))})}});
    Reject([&] { uncertain.Reference(writableId, consumer, true, 7); },
        "container acquired an uncertain filter attachment");
}
}

int main()
{
    try
    {
        ConfigurationIsTypedAndScoped();
        CatalogBindsOwnerEpochAndVisibility();
        IntentJournalRetainsNonceAndUncertainOutcome();
        CatalogRejectsMalformedScopeAndIntent();
        TypedRequestShapesRejectExtrasAndMissingFields();
        ContainerReferencesRequireDetachedWritableLayer();
        std::cout << "HCS container configuration/catalog checks passed.\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
