// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Windows.h>
#include <objbase.h>
#include "HcsNamespaceReference.h"
#include <iostream>

namespace
{
    using NanaBox::HcsNamespaceIdentity;
    using NanaBox::HcsNamespaceReferenceTarget;
    using NanaBox::PersistedHcsTarget;
    using Json = nlohmann::json;
    int Checks = 0, Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Rejects(F&& f) { try { f(); return false; } catch (...) { return true; } }
    Json Config(HcsNamespaceIdentity const& id)
    {
        Json value{{"Version", 7}, {"Name", "FriendlyName"}};
        NanaBox::WriteHcsNamespaceConfiguration(value, id);
        return value;
    }
    Json Lease()
    {
        return {{"Role", "Runtime"}, {"Owner", "owner"}};
    }
}

int main()
{
    auto global = HcsNamespaceIdentity::CreateGlobal();
    auto scoped = HcsNamespaceIdentity::Create("7f4a218b-b4a4-46d9-8f62-bfb908709124");
    Check(global.NamespaceId.empty() && global.HasKernelId() && global.KernelId.size() == 36,
          "global identity has empty scope and unique kernel GUID");
    Check(scoped.Scoped() && scoped.HasKernelId() && scoped.KernelId.size() == 36,
          "scoped identity has scope and unique kernel GUID");
    Check(global.KernelId != scoped.KernelId, "generated kernel identities are distinct");

    auto config = Config(scoped);
    auto parsed = NanaBox::ParseHcsNamespaceConfiguration(config);
    Check(NanaBox::SameHcsNamespaceIdentity(parsed, scoped), "configuration serialize/parse preserves identity");
    auto target = PersistedHcsTarget::Parse(config);
    Check(target.KernelId == scoped.KernelId && target.KernelId != "FriendlyName",
          "persistent identity selects kernel GUID rather than friendly name");
    Check(HcsNamespaceIdentity{}.KernelName("FriendlyName") == "FriendlyName",
          "empty legacy identity falls back to friendly name");

    auto beforeClone = config;
    NanaBox::RegenerateClonedHcsNamespaceConfiguration(config);
    auto clone = PersistedHcsTarget::Parse(config);
    Check(clone.Identity.NamespaceId == scoped.NamespaceId, "clone preserves namespace scope");
    Check(clone.Identity.HasKernelId() && clone.KernelId != target.KernelId,
          "clone regenerates persistent kernel identity");
    Check(!target.Same(clone), "original and clone targets do not compare equal");
    Check(PersistedHcsTarget::Parse(beforeClone).Same(target), "clone operation leaves source configuration unchanged");

    Json ledger{{"ArtifactLedgerSchema", 1}};
    auto lease = Lease();
    HcsNamespaceReferenceTarget reference{scoped.NamespaceId, scoped.KernelId, true};
    reference.Publish(ledger, lease);
    Check(ledger.at("ArtifactLedgerSchema") == 2, "persistent reference promotes artifact store schema to 2");
    Check(lease.at("ReferenceProtocol") == 2 && lease.at("NamespaceId") == scoped.NamespaceId,
          "protocol 2 publishes explicit namespace and identity");
    auto parsedReference = HcsNamespaceReferenceTarget::Parse(lease);
    Check(parsedReference.PersistentIdentity && parsedReference.NamespaceId == scoped.NamespaceId &&
          parsedReference.KernelId == scoped.KernelId, "protocol 2 roundtrip retains persistent identity");
    Check(parsedReference.Same(target), "reference target binds to the persisted runtime target");

    auto globalLease = Lease();
    HcsNamespaceReferenceTarget globalReference{global.NamespaceId, global.KernelId, true};
    Json globalLedger{{"ArtifactLedgerSchema", 1}};
    globalReference.Publish(globalLedger, globalLease);
    Check(globalLedger.at("ArtifactLedgerSchema") == 2 && globalLease.at("ReferenceProtocol") == 2 &&
          globalLease.at("NamespaceId").get<std::string>().empty(),
          "protocol 2 preserves explicit global namespace with persistent identity");
    Check(HcsNamespaceReferenceTarget::Parse(globalLease).PersistentIdentity,
          "empty namespace protocol 2 remains explicitly persistent");

    auto legacyLease = Lease();
    legacyLease["KernelId"] = "FriendlyName";
    legacyLease["ReferenceProtocol"] = 1;
    auto legacy = HcsNamespaceReferenceTarget::Parse(legacyLease);
    Check(!legacy.PersistentIdentity && legacy.KernelId == "FriendlyName",
          "protocol 1 remains an explicitly legacy global reference");
    auto malformed = lease;
    malformed["KernelId"] = "";
    Check(Rejects([&] { (void)HcsNamespaceReferenceTarget::Parse(malformed); }),
          "protocol 2 rejects empty persistent kernel identity");
    malformed = lease;
    malformed["NamespaceId"] = "not-a-guid";
    Check(Rejects([&] { (void)HcsNamespaceReferenceTarget::Parse(malformed); }),
          "protocol 2 rejects malformed namespace GUID");

    auto noIdentity = Json{{"Version", 7}, {"Name", "FriendlyName"}, {"HcsIdentity", nullptr}};
    Check(NanaBox::ParseHcsNamespaceConfiguration(noIdentity).KernelId.empty(),
          "version 7 null identity remains legacy/global");
    auto missingV6 = Json{{"Version", 6}, {"Name", "FriendlyName"}};
    Check(Rejects([&] { (void)NanaBox::ParseHcsNamespaceConfiguration(missingV6); }),
          "version 6 rejects missing explicit identity");

    std::cout << "Namespace identity production helper checks: " << Checks
              << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
