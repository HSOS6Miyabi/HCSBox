// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "HcnNamespaceEndpointMembership.h"
#include <iostream>
#include <optional>
#include <string>

namespace
{
    using namespace NanaBox::HcnNamespaceEndpointMembership;
    std::string const Space = "a1111111-1111-4111-8111-111111111111";
    std::string const Peer = "b2222222-2222-4222-8222-222222222222";
    std::string const Network = "c3333333-3333-4333-8333-333333333333";
    std::string const Other = "d4444444-4444-4444-8444-444444444444";
    std::string const BracedPeer = "{B2222222-2222-4222-8222-222222222222}";

    Json Member(std::string const& id) { return {{"Type", "Endpoint"}, {"Data", {{"ID", id}}}}; }
    Json Settings(std::string const& verb = "Add")
    { return {{"ResourceType", "Endpoint"}, {"RequestType", verb}, {"Settings", {{"EndpointId", BracedPeer}}}}; }

    unsigned Checks = 0, Failures = 0;
    void Check(bool ok, char const* label)
    {
        ++Checks;
        if (!ok) { ++Failures; std::cerr << "FAIL: " << label << '\n'; }
    }

    struct Fixture
    {
        Observation Current{{{"ID", Space}, {"Type", "Host"}, {"Owner", "same namespace owner"}}, true};
        Observation BeforeEndpoint{{{"ID", Peer}, {"Owner", "NanaBox.ResourceManager"}, {"HostComputeNetwork", Network}}, true};
        Observation After, AfterEndpoint;
        std::optional<Observation> DuringEndpoint;
        unsigned Applies = 0, EndpointReads = 0, NamespaceReads = 0;
        bool ReadFailed = false, ApplyFailed = false;

        void Ready(bool add, std::string const& type = "Host", unsigned int flags = 0)
        {
            Current.Properties["Type"] = type;
            Current.Properties["Resources"] = Json::array({Member(Other)});
            BeforeEndpoint.Properties["Flags"] = flags;
            if (!add)
            {
                Current.Properties["Resources"].push_back(Member(BracedPeer));
                BeforeEndpoint.Properties["HostComputeNamespace"] = Space;
            }
            After = Current;
            AfterEndpoint = BeforeEndpoint;
            if (add)
            {
                After.Properties["Resources"] = Json::array({Member(Peer), Member(Other)}); // reorder is benign
                AfterEndpoint.Properties["HostComputeNamespace"] = "{A1111111-1111-4111-8111-111111111111}";
            }
            else
            {
                After.Properties["Resources"] = Json::array({Member(Other)});
                AfterEndpoint.Properties.erase("HostComputeNamespace");
            }
        }

        Json Run(Json const& expected, Json const& settings = Settings())
        {
            return Execute(Space, expected, Parse(settings),
                [&](std::string const& id)
                {
                    Check(id == Peer, "only exact canonical endpoint is queried");
                    ++EndpointReads;
                    if (Applies) return AfterEndpoint;
                    return EndpointReads > 1 && DuringEndpoint ? *DuringEndpoint : BeforeEndpoint;
                },
                [&](Json const& payload, auto verify)
                {
                    verify(Current);
                    ++Applies;
                    Check(payload == Json{{"ResourceType", "Endpoint"}, {"RequestType", settings.at("RequestType")},
                        {"Settings", {{"EndpointId", "{" + Peer + "}"}}}}, "original typed HCN wire contract");
                    if (ApplyFailed) throw std::runtime_error("injected failure while submitting");
                },
                [&]
                {
                    ++NamespaceReads;
                    if (ReadFailed) throw std::runtime_error("injected query failure");
                    return After;
                });
        }
    };

    void Reject(Fixture& f, Json const& expected, char const* label, Json const& settings = Settings())
    {
        bool rejected = false;
        try { (void)f.Run(expected, settings); } catch (std::exception const&) { rejected = true; }
        Check(rejected && !f.Applies && !f.NamespaceReads, label);
    }

    void Outcome(Fixture& f, bool read, bool verified, char const* label, Json const& settings = Settings())
    {
        auto result = f.Run(f.Current.Properties, settings);
        Check(f.Applies == 1 && f.NamespaceReads == 1 && result.at("Applied") == true &&
            result.at("ReadbackSucceeded") == read && result.at("MembershipVerified") == verified &&
            result.contains("Properties") == read && result.contains("ReadbackError") == !read &&
            result.contains("Notice") == (read && !verified), label);
    }
}

int main()
{
    using namespace NanaBox::HcnNamespaceEndpointMembership;
    for (auto const* type : {"Host", "Guest"})
        for (unsigned int flags : {0u, 1u})
        {
            Fixture add, remove;
            add.Ready(true, type, flags);
            Outcome(add, true, true, "add verified, including guest and remote");
            remove.Ready(false, type, flags);
            remove.AfterEndpoint.Properties["HostComputeNamespace"] = "{00000000-0000-0000-0000-000000000000}";
            Outcome(remove, true, true, "remove verified, including guest and remote", Settings("Remove"));
        }

    Fixture empty;
    Check(Members(empty.Current.Properties).empty(), "omitted empty resource list is valid");
    Fixture old; old.Ready(true);
    auto inspection = Json{{"Kind", "Namespace"}, {"Id", Space}, {"Managed", true}, {"Properties", old.Current.Properties}};
    Check(VerifiedInspection("{A1111111-1111-4111-8111-111111111111}", inspection), "canonical inspect arm");
    auto invalid = inspection; invalid["Properties"]["ID"] = Other;
    Check(!VerifiedInspection(Space, invalid), "wrong provider ID cannot authorize edit");
    invalid = inspection; invalid["Id"] = Other;
    Check(!VerifiedInspection(Space, invalid), "wrong response ID cannot authorize edit");
    invalid = inspection; invalid["Success"] = false;
    Check(!VerifiedInspection(Space, invalid), "failed response cannot authorize edit");

    Reject(old, nullptr, "no expert or guided write without inspect");
    auto expected = old.Current.Properties;
    old.Current.Properties["Resources"].push_back(Member(Peer));
    Reject(old, expected, "external endpoint change after inspection invalidates write");
    old.Current.Properties = expected;
    auto extra = Settings(); extra["Settings"]["ContainerId"] = Peer;
    Reject(old, expected, "extra membership setting not forwarded", extra);
    Reject(old, expected, "Update never reaches HCN", Settings("Update"));
    old.Current.Properties["Type"] = "HostDefault";
    Reject(old, old.Current.Properties, "default namespace is not a target");
    old.Current.Properties = expected; old.Current.Registered = false;
    Reject(old, expected, "namespace lost registration");
    old.Current.Registered = true; old.Current.Properties["ID"] = Other;
    Reject(old, old.Current.Properties, "mismatched namespace ID even with matching snapshot");
    old.Current.Properties = expected;
    old.Current.Properties["Resources"].push_back(Member(Other));
    Reject(old, old.Current.Properties, "duplicate canonical membership, not proof");
    old.Current.Properties = expected; old.Current.Properties["Resources"] = nullptr;
    Reject(old, old.Current.Properties, "null membership, not an empty list");
    old.Current.Properties = expected; old.Current.Properties["Oversize"] = std::string(MaximumProperties, 'x');
    Reject(old, old.Current.Properties, "oversize proof fails closed");

    auto preflight = [&](char const* label, auto change)
    {
        Fixture f; f.Ready(true); change(f);
        Reject(f, f.Current.Properties, label);
    };
    preflight("missing endpoint registration", [](auto& f) { f.BeforeEndpoint.Registered = false; });
    preflight("wrong endpoint owner", [](auto& f) { f.BeforeEndpoint.Properties["Owner"] = "someone else"; });
    preflight("wrong endpoint ID", [](auto& f) { f.BeforeEndpoint.Properties["ID"] = Other; });
    preflight("does not move an endpoint out of another namespace", [](auto& f) { f.BeforeEndpoint.Properties["HostComputeNamespace"] = Other; });
    preflight("misleading empty association blocks Add", [](auto& f) { f.Current.Properties["Resources"].push_back(Member(BracedPeer)); });
    preflight("malformed namespace association does not imply no association", [](auto& f) { f.BeforeEndpoint.Properties["HostComputeNamespace"] = 0; });
    for (auto key : {"HostComputeNetwork","HostComputeNamespace","Owner","Flags"})
    {
        Fixture f;
        f.Ready(true);
        f.DuringEndpoint = f.BeforeEndpoint;
        if (std::string_view(key) == "Flags") f.DuringEndpoint->Properties[key] = 1;
        else f.DuringEndpoint->Properties[key] = Other;
        Reject(f, f.Current.Properties, "endpoint change during preflight blocks native submission");
    }
    Fixture remove; remove.Ready(false); remove.BeforeEndpoint.Properties.erase("HostComputeNamespace");
    Reject(remove, remove.Current.Properties, "one-sided removal is refused", Settings("Remove"));

    auto post = [&](bool read, char const* label, auto change)
    {
        Fixture f; f.Ready(true); change(f);
        Outcome(f, read, false, label);
    };
    post(false, "post-apply query failure retains applied and does not retry", [](auto& f) { f.ReadFailed = true; });
    post(false, "post-apply namespace registration loss withholds properties", [](auto& f) { f.After.Registered = false; });
    post(false, "post-apply namespace type changes", [](auto& f) { f.After.Properties["Type"] = "Guest"; });
    post(false, "post-apply namespace owner changes", [](auto& f) { f.After.Properties["Owner"] = "replacement"; });
    post(false, "post-apply namespace ID changes", [](auto& f) { f.After.Properties["ID"] = Other; });
    post(false, "post-apply endpoint owner changes", [](auto& f) { f.AfterEndpoint.Properties["Owner"] = "replacement"; });
    post(false, "post-apply endpoint ID changes", [](auto& f) { f.AfterEndpoint.Properties["ID"] = Other; });
    post(false, "post-apply endpoint registration loss", [](auto& f) { f.AfterEndpoint.Registered = false; });
    post(false, "post-apply endpoint network changes", [](auto& f) { f.AfterEndpoint.Properties["HostComputeNetwork"] = Other; });
    post(false, "post-apply endpoint local/remote location changes", [](auto& f) { f.AfterEndpoint.Properties["Flags"] = 1; });
    post(true, "success does not prove the endpoint-side association", [](auto& f) { f.AfterEndpoint.Properties.erase("HostComputeNamespace"); });
    post(true, "success does not prove the namespace membership set", [](auto& f) { f.After.Properties["Resources"] = Json::array({Member(Peer)}); });

    Fixture rejected; rejected.Ready(true); rejected.ApplyFailed = true;
    bool failed = false;
    try { (void)rejected.Run(rejected.Current.Properties); } catch (std::runtime_error const&) { failed = true; }
    Check(failed && rejected.Applies == 1 && rejected.NamespaceReads == 0, "native failure is not replayed or reported as applied");

    std::cout << "HcnNamespaceEndpointMembership: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
