// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define NOMINMAX
#include <Windows.h>
#include "HcsLayerOverlayCatalog.h"
#include "HcsLayerRequest.h"
#include <iostream>
#include <stdexcept>

using NanaBox::HcsLayers::OverlayCatalog;
using Json = nlohmann::json;

namespace
{
    constexpr char LeaseA[] = "11111111-1111-4111-8111-111111111111";
    constexpr char LeaseB[] = "12121212-1212-4212-8212-121212121212";
    constexpr char DiskA[] = "22222222-2222-4222-8222-222222222222";
    constexpr char DiskB[] = "23232323-2323-4232-8232-232323232323";
    constexpr char OwnerA[] = "33333333-3333-4333-8333-333333333333";
    constexpr char OwnerB[] = "34343434-3434-4434-8434-343434343434";
    constexpr char ParentA[] = "44444444-4444-4444-8444-444444444444";
    constexpr char ParentB[] = "45454545-4545-4454-8454-454545454545";
    constexpr char NonceA[] = "55555555-5555-4555-8555-555555555555";

    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    bool Rejects(auto&& operation)
    {
        try { operation(); return false; }
        catch (...) { return true; }
    }

    Json Lease(char const* leaseId = LeaseA, char const* diskId = DiskA,
               Json owners = Json::array({OwnerA}), char const* phase = "Ready",
               char const* stage = "Attached", char const* diskIdentity = "123:0123456789abcdef0123456789abcdef",
               std::string mountPath = "\\\\?\\Volume{aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa}\\",
               std::string mountIdentity = "123:0123456789abcdef0123456789abcdef", Json parents = Json::array({ParentA}),
               char const* operation = "Acquire")
    {
        return {{"Id", leaseId}, {"DiskId", diskId}, {"Parents", std::move(parents)},
            {"Owners", std::move(owners)}, {"FilterType", "WCIFS"}, {"Phase", phase},
            {"Stage", stage}, {"Operation", operation}, {"OperationId", NonceA},
            {"LastHResult", 0}, {"DiskIdentity", diskIdentity}, {"DirectoryWitness", Json{{"Version", 1},
                {"LayerId", diskId}, {"DirectoryIdentity", "123:fedcba9876543210fedcba9876543210"}}},
            {"MountPath", std::move(mountPath)}, {"MountIdentity", std::move(mountIdentity)}};
    }

    OverlayCatalog CatalogWith(Json lease, std::uint64_t revision = 4)
    {
        return OverlayCatalog({{"Version", 1}, {"Revision", revision}, {"Leases", Json::array({std::move(lease)})}});
    }

    void OwnerSetsAndDiskUniquenessAreEnforced()
    {
        auto multiOwner = Lease(LeaseA, DiskA, Json::array({OwnerA, OwnerB}));
        auto catalog = CatalogWith(multiOwner);
        Check(catalog.Find(LeaseA).at("Owners").size() == 2,
            "distinct overlay owners were not retained in the lease record");

        auto duplicateOwners = Lease(LeaseA, DiskA, Json::array({OwnerA, OwnerA}));
        Check(Rejects([&] { (void)CatalogWith(duplicateOwners); }), "duplicate owners were accepted");
        Check(Rejects([&] {
            (void)OverlayCatalog({{"Version", 1}, {"Revision", 4}, {"Leases", Json::array({
                Lease(LeaseA, DiskA), Lease(LeaseB, DiskA)})}});
        }), "duplicate disk lease was accepted");
    }

    void RevisionAndNonceFieldsAreValidated()
    {
        auto catalog = CatalogWith(Lease());
        auto before = catalog.Snapshot();
        Check(Rejects([&] { catalog.Advance(3); }), "stale overlay revision was accepted");
        Check(catalog.Snapshot() == before, "stale revision rejection mutated overlay catalog");
        catalog.Advance(4);
        Check(catalog.Snapshot().at("Revision") == 5, "current overlay revision did not advance exactly once");

        auto badNonce = Lease(); badNonce["OperationId"] = "not-a-uuid";
        Check(Rejects([&] { (void)CatalogWith(badNonce); }), "noncanonical operation nonce was accepted");
        auto badId = Lease(); badId["Id"] = "AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA";
        Check(Rejects([&] { (void)CatalogWith(badId); }), "noncanonical lease ID was accepted");
        auto badDiskIdentity = Lease(); badDiskIdentity["DiskIdentity"] = "0123:0123456789abcdef0123456789abcdef";
        Check(Rejects([&] { (void)CatalogWith(badDiskIdentity); }), "disk identity with noncanonical serial was accepted");
        auto zeroMountIdentity = Lease(); zeroMountIdentity["MountIdentity"] = "123:00000000000000000000000000000000";
        Check(Rejects([&] { (void)CatalogWith(zeroMountIdentity); }), "zero root identity was accepted");
    }

    void OverlayLayerRequestsRejectUnknownAndMalformedValues()
    {
        Json request{{"Version", 1}, {"Action", "HcsLayerAttachOverlayFilter"},
            {"ExpectedRevision", 4}, {"Id", LeaseA}};
        auto parsed = NanaBox::HcsLayers::Parse(request);
        Check(parsed.Operation == NanaBox::HcsLayers::Action::AttachOverlayFilter && parsed.Id == LeaseA,
            "valid overlay filter request did not parse");

        auto unknown = request; unknown["OverlayPath"] = "C:\\host.vhdx";
        Check(Rejects([&] { (void)NanaBox::HcsLayers::Parse(unknown); }),
            "unknown caller-selected overlay path was accepted");
        for (auto version : {Json(nullptr), Json(true), Json("1"), Json::parse("18446744073709551616")})
        {
            auto bad = request; bad["Version"] = version;
            Check(Rejects([&] { (void)NanaBox::HcsLayers::Parse(bad); }),
                "null/Boolean/string/overflow overlay request version was accepted");
        }
        for (auto action : {Json(nullptr), Json(true), Json(1)})
        {
            auto bad = request; bad["Action"] = action;
            Check(Rejects([&] { (void)NanaBox::HcsLayers::Parse(bad); }),
                "non-string overlay request action was accepted");
        }
        auto nullId = request; nullId["Id"] = nullptr;
        Check(Rejects([&] { (void)NanaBox::HcsLayers::Parse(nullId); }), "null overlay request ID was accepted");
        auto badRevision = request; badRevision["ExpectedRevision"] = true;
        Check(Rejects([&] { (void)NanaBox::HcsLayers::Parse(badRevision); }),
            "Boolean overlay request revision was accepted as an integer");
    }

    void ParentAndDiskReferencesBlockMutationsUntilReleased()
    {
        for (auto const* phase : {"Pending", "Ready", "Uncertain"})
        {
            auto record = Lease(LeaseA, DiskA, Json::array({OwnerA}), phase,
                phase == std::string("Ready") ? "Attached" : "AttachIntent");
            if (std::string(phase) == "Uncertain") record["LastHResult"] = 0x80004005u;
            auto catalog = CatalogWith(record);
            Check(Rejects([&] { catalog.RequireUnreferenced(DiskA, true); }),
                "active or uncertain lease failed to protect its scratch disk");
            Check(Rejects([&] { catalog.RequireUnreferenced(ParentA, false); }),
                "active or uncertain lease failed to protect its antecedent");
        }
        auto released = CatalogWith(Lease(LeaseA, DiskA, Json::array(), "Released", "Detached",
            "123:0123456789abcdef0123456789abcdef", "", "", Json::array({ParentA}), "Release"));
        released.RequireUnreferenced(DiskA, true);
        released.RequireUnreferenced(ParentA, false);
    }

    void PhaseAndStageContractsRejectMalformedRecords()
    {
        auto invalidPhase = Lease(); invalidPhase["Phase"] = "Restored";
        Check(Rejects([&] { (void)CatalogWith(invalidPhase); }), "unknown overlay phase was accepted");
        auto invalidStage = Lease(); invalidStage["Stage"] = "MountedButNotReally";
        Check(Rejects([&] { (void)CatalogWith(invalidStage); }), "unknown overlay stage was accepted");
        auto invalidReadyStage = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Ready", "DetachIntent");
        Check(Rejects([&] { (void)CatalogWith(invalidReadyStage); }), "Ready lease with non-Attached stage was accepted");
        auto invalidReleased = Lease(LeaseA, DiskA, Json::array(), "Released", "DiskDetachIntent");
        Check(Rejects([&] { (void)CatalogWith(invalidReleased); }), "released lease before Detached stage was accepted");
        auto invalidPendingDetached = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Pending", "Detached",
            "123:0123456789abcdef0123456789abcdef", "", "");
        Check(Rejects([&] { (void)CatalogWith(invalidPendingDetached); }),
            "pending lease at terminal detached stage was accepted");
        auto invalidMultiOwnerPending = Lease(LeaseA, DiskA, Json::array({OwnerA, OwnerB}), "Pending", "AttachIntent");
        Check(Rejects([&] { (void)CatalogWith(invalidMultiOwnerPending); }),
            "pending lease with multiple owners was accepted");
        auto reserved = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Pending", "Reserved",
            "123:0123456789abcdef0123456789abcdef", "", "");
        Check(CatalogWith(reserved).Find(LeaseA).at("Stage") == "Reserved",
            "reserved lease with intentionally absent mount evidence was rejected");
        auto mountedWithoutEvidence = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Pending", "Mounted",
            "123:0123456789abcdef0123456789abcdef", "", "");
        Check(Rejects([&] { (void)CatalogWith(mountedWithoutEvidence); }),
            "Mounted stage without volume/root evidence was accepted");
    }

    void MountedEvidenceIsRequiredForAttachedState()
    {
        auto missingPath = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Ready", "Attached",
            "123:0123456789abcdef0123456789abcdef", "", "123:0123456789abcdef0123456789abcdef");
        Check(Rejects([&] { (void)CatalogWith(missingPath); }), "Attached lease without mount path evidence was accepted");
        auto missingIdentity = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Ready", "Attached",
            "123:0123456789abcdef0123456789abcdef",
            "\\\\?\\Volume{aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa}\\", "");
        Check(Rejects([&] { (void)CatalogWith(missingIdentity); }), "Attached lease without mount identity evidence was accepted");
    }

    void FailedRestoreRetainsOwnersAndResourcePins()
    {
        auto uncertainRecord = Lease(LeaseA, DiskA, Json::array({OwnerA}), "Uncertain", "DetachIntent",
            "123:0123456789abcdef0123456789abcdef",
            "\\\\?\\Volume{aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa}\\",
            "123:fedcba9876543210fedcba9876543210", Json::array({ParentA}), "Recover");
        uncertainRecord["LastHResult"] = 0x80004005u;
        auto uncertain = CatalogWith(uncertainRecord);
        Check(uncertain.Find(LeaseA).at("Owners") == Json::array({OwnerA}),
            "uncertain restore discarded its lease owner");
        Check(Rejects([&] { uncertain.RequireUnreferenced(DiskA, true); }),
            "uncertain restore released its scratch disk reference");
        Check(Rejects([&] { uncertain.RequireUnreferenced(ParentA, false); }),
            "uncertain restore released its parent reference");
    }
}

int main()
{
    try
    {
        OwnerSetsAndDiskUniquenessAreEnforced();
        RevisionAndNonceFieldsAreValidated();
        OverlayLayerRequestsRejectUnknownAndMalformedValues();
        ParentAndDiskReferencesBlockMutationsUntilReleased();
        PhaseAndStageContractsRejectMalformedRecords();
        MountedEvidenceIsRequiredForAttachedState();
        FailedRestoreRetainsOwnersAndResourcePins();
        std::cout << "HCS overlay catalog tests passed (6 focused cases).\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "HCS overlay catalog test failed: " << error.what() << '\n';
        return 1;
    }
}
