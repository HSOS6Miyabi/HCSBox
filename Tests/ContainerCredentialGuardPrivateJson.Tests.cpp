// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcsContainerCredentialGuard.h"
#include <iostream>
#include <string>
#include <utility>

using namespace NanaBox::ContainerCCG;
namespace {
unsigned Checks = 0, Failures = 0;
void Check(bool pass, char const* name) {
    ++Checks;
    if (!pass) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
}

struct ProbeEffects final : Effects {
    Catalog disk;
    std::string owner = "S-1-5-21-1001";
    int saves = 0, failSaveAt = 0, queries = 0, modifies = 0, fences = 0, capabilityReads = 0, retireCalls = 0;
    bool failRetire = false, protectedSecret = true;

    Catalog ReadLocked() override { return disk; }
    void SaveLocked(Catalog const& value) override {
        ++saves;
        if (saves == failSaveAt) throw std::runtime_error("fixture catalog commit failed");
        disk = ParseCatalog(PublicCatalog(value));
    }
    std::string AuthenticatedOwnerSid() override { return owner; }
    std::string NewEpoch() override { return "fresh-epoch"; }
    void FenceRemovalConsumersLocked(Record const&) override { ++fences; }
    Support Capability() const override { ++const_cast<ProbeEffects*>(this)->capabilityReads; return Support::Available; }
    std::vector<Instance> QueryPrivate() override { ++queries; return {}; }
    std::uint32_t ModifyPrivate(Json const&) override { ++modifies; return 0; }
    bool RetireProtectedSecretLocked(Record const& record) override {
        ++retireCalls;
        if (record.OwnerSid != owner || record.State != Phase::Removed || !record.SecretRetirementPending)
            throw std::runtime_error("fixture retirement scope mismatch");
        if (failRetire) throw std::runtime_error("fixture secret delete failed");
        protectedSecret = false;
        return true;
    }
};

void WipeHelpers() {
    unsigned char bytes[] = {0x43, 0x43, 0x47, 0xff};
    WipeBytes(bytes, sizeof(bytes));
    bool zero = true;
    for (auto byte : bytes) zero = zero && byte == 0;
    Check(zero, "WipeBytes overwrites every byte");

    std::string value = "PRIVATE_JSON_STRING_SENTINEL";
    WipeString(value);
    Check(value.empty(), "WipeString clears the guarded string");

    Json tree{{"COOKIE_KEY_SENTINEL", "COOKIE_VALUE_SENTINEL"},
        {"Nested", Json::array({"CREDENTIAL_VALUE_SENTINEL", Json::binary({0x41, 0x42, 0x43})})}};
    WipePrivateJson(tree);
    Check(tree.empty(), "WipePrivateJson empties nested object, array, key and binary tree");
}

void GuardOwnership() {
    constexpr char secret[] = "PRIVATE_JSON_MOVE_SENTINEL";
    PrivateJson source(Json{{"CredentialSpec", secret}, {"Nested", Json::array({secret})}});
    PrivateJson moved(std::move(source));
    Check(moved.Value.at("CredentialSpec") == secret, "move construction transfers the guarded tree");

    PrivateJson destination(Json{{"OldCookie", "OLD_COOKIE_SENTINEL"}});
    destination = std::move(moved);
    Check(destination.Value.at("CredentialSpec") == secret && destination.Value.at("Nested").at(0) == secret,
        "move assignment transfers the guarded nested values");

    auto released = destination.Release();
    Check(destination.Value.empty() && released.at("CredentialSpec") == secret,
        "Release transfers the tree to a new owner without clearing its value");
    PrivateJson finalOwner(std::move(released));
    Check(finalOwner.Value.at("CredentialSpec") == secret,
        "a new guard can immediately take released ownership");

    bool unwound = false;
    try {
        PrivateJson scoped(Json{{"Cookie", "EXCEPTION_SCOPE_SENTINEL"}});
        throw std::runtime_error("static fixture error");
    } catch (std::runtime_error const& e) {
        unwound = std::string(e.what()) == "static fixture error";
    }
    Check(unwound, "guard scope unwinds through an exception without replacing the error");
}

void SecretBearingHelperTrees() {
    AddInput input{"fixture-id", Transport::Lrpc, Secret(R"({"DomainJoinConfig":{"DnsTreeName":"fixture.invalid"}})")};
    PrivateJson request(PrivateAddDocument(input));
    Check(request.Value.at("Settings").at("OperationDetails").at("CredentialSpec") == input.CredentialSpec.PrivateValue(),
        "typed add payload preserves the input only inside a PrivateJson guard");

    Json response{{"Properties", Json::array({Json{{"Instances", Json::array({Json{
        {"Id", "fixture-id"},
        {"CredentialGuard", {{"Cookie", "COOKIE_RESPONSE_SENTINEL"}, {"CredentialSpec", "CREDENTIAL_RESPONSE_SENTINEL"},
            {"RpcEndpoint", "fixture-endpoint"}, {"Transport", "LRPC"}}}}})}}})}};
    PrivateJson guardedResponse(std::move(response));
    auto inventory = ParsePrivateInventory(guardedResponse.Value);
    Check(inventory.size() == 1 && inventory[0].Cookie.PrivateValue() == "COOKIE_RESPONSE_SENTINEL" &&
        inventory[0].CredentialSpec.PrivateValue() == "CREDENTIAL_RESPONSE_SENTINEL",
        "private inventory copies response secrets into Secret-owned fields");
    Check(guardedResponse.Value.at("Properties").at(0).at("Instances").at(0)
        .at("CredentialGuard").at("Cookie") == "COOKIE_RESPONSE_SENTINEL",
        "response tree remains owned by its PrivateJson guard during parsing");
}

void WrapperPreflight() {
    auto stale = AddInput{"stale-id", Transport::Lrpc, Secret(R"({"CmsPlugins":[]})")};
    ProbeEffects staleEffects;
    staleEffects.disk = Catalog{5, {Record{"existing", staleEffects.owner, "current-epoch", Transport::Lrpc,
        Phase::Active, 0, PendingAction::None, Submission::Prepared, false}}};
    bool staleRejected = false;
    try { (void)ExecuteWithEffects(staleEffects, {Action::Add, 4, "stale-id", {}}, &stale); }
    catch (std::exception const& e) { staleRejected = std::string(e.what()) == "Stale CCG catalog revision"; }
    Check(staleRejected && staleEffects.queries == 0 && staleEffects.modifies == 0 && staleEffects.saves == 0 && staleEffects.capabilityReads == 0,
        "actual shared Effects wrapper rejects stale revision before native inventory or mutation");

    ProbeEffects foreignEffects;
    foreignEffects.disk = Catalog{5, {Record{"foreign-id", "S-1-5-21-2002", "foreign-epoch", Transport::Lrpc,
        Phase::Active, 0, PendingAction::None, Submission::Prepared, false}}};
    bool foreignRejected = false;
    try { (void)ExecuteWithEffects(foreignEffects, {Action::Remove, 5, "foreign-id", "foreign-epoch"}); }
    catch (std::exception const& e) { foreignRejected = std::string(e.what()) == "CCG ownership, epoch or state mismatch"; }
    Check(foreignRejected && foreignEffects.queries == 0 && foreignEffects.fences == 0 && foreignEffects.modifies == 0 && foreignEffects.capabilityReads == 0,
        "foreign owner is rejected before native inventory, consumer fence or mutation");

    ProbeEffects epochEffects;
    epochEffects.disk = Catalog{5, {Record{"owned-id", epochEffects.owner, "current-epoch", Transport::Lrpc,
        Phase::Active, 0, PendingAction::None, Submission::Prepared, false}}};
    bool epochRejected = false;
    try { (void)ExecuteWithEffects(epochEffects, {Action::Remove, 5, "owned-id", "stale-epoch"}); }
    catch (std::exception const& e) { epochRejected = std::string(e.what()) == "CCG ownership, epoch or state mismatch"; }
    Check(epochRejected && epochEffects.queries == 0 && epochEffects.fences == 0 && epochEffects.modifies == 0 && epochEffects.capabilityReads == 0,
        "stale epoch is rejected before native inventory, consumer fence or mutation");
}

void SecretRetirement() {
    ProbeEffects effects;
    constexpr char owner[] = "S-1-5-21-1001";
    effects.disk = Catalog{9, {Record{"retired-id", owner, "retired-epoch", Transport::Lrpc,
        Phase::Removed, 0, PendingAction::None, Submission::ReturnedSuccess, true}}};
    effects.failRetire = true;
    auto inspect = ExecuteWithEffects(effects, {Action::Inspect, 9, "retired-id", "retired-epoch"});
    Check(inspect.Rows.size() == 1 && inspect.Rows[0].State == Phase::Removed &&
        inspect.Rows[0].SecretRetirementPending && effects.retireCalls == 0 && effects.queries == 0 && effects.modifies == 0,
        "Inspect exposes pending retirement without querying native inventory or deleting secrets");

    auto failed = ExecuteWithEffects(effects, {Action::Reconcile, 9, "retired-id", "retired-epoch"});
    Check(failed.Rows.size() == 1 && failed.Rows[0].SecretRetirementPending &&
        failed.Notice.find("retirement is pending") != std::string::npos && effects.retireCalls == 1 &&
        effects.saves == 0 && effects.queries == 0 && effects.modifies == 0 && effects.protectedSecret,
        "retirement failure retains the marker and does not cross the native boundary");

    effects.failRetire = false;
    auto completed = ExecuteWithEffects(effects, {Action::Reconcile, 9, "retired-id", "retired-epoch"});
    Check(completed.Rows.empty() && effects.disk.Revision == 10 && !effects.disk.Records[0].SecretRetirementPending &&
        !effects.protectedSecret && effects.retireCalls == 2 && effects.saves == 1 &&
        effects.queries == 0 && effects.modifies == 0,
        "Reconcile retries exact owned-secret retirement and clears the durable marker without native query");

    ProbeEffects commitFailure;
    commitFailure.disk = Catalog{12, {Record{"commit-failure", owner, "commit-epoch", Transport::Lrpc,
        Phase::Removed, 0, PendingAction::None, Submission::ReturnedSuccess, true}}};
    commitFailure.failSaveAt = 1;
    auto notCommitted = ExecuteWithEffects(commitFailure, {Action::Reconcile, 12, "commit-failure", "commit-epoch"});
    Check(notCommitted.Revision == commitFailure.disk.Revision && notCommitted.Rows.size() == 1 &&
        notCommitted.Rows[0].SecretRetirementPending && !commitFailure.protectedSecret &&
        commitFailure.queries == 0 && commitFailure.modifies == 0,
        "failed catalog commit after secret deletion returns the authoritative durable revision");
    commitFailure.failSaveAt = 0;
    auto retried = ExecuteWithEffects(commitFailure, {Action::Reconcile, notCommitted.Revision,
        "commit-failure", "commit-epoch"});
    Check(retried.Revision == 13 && retried.Rows.empty() &&
        !commitFailure.disk.Records[0].SecretRetirementPending && commitFailure.queries == 0 &&
        commitFailure.modifies == 0,
        "missing retired secret is idempotently confirmed and marker cleanup recovers on retry");
}
}

int main() {
    WipeHelpers(); GuardOwnership(); SecretBearingHelperTrees(); WrapperPreflight(); SecretRetirement();
    std::cout << "Container CCG PrivateJson checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
