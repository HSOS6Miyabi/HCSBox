// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define NOMINMAX
#include <Windows.h>
#include "HcsLayerCatalog.h"
#include <iostream>
#include <stdexcept>

using NanaBox::HcsLayers::Catalog;
using Json = nlohmann::json;

namespace
{
    constexpr char LayerId[] = "11111111-1111-4111-8111-111111111111";
    constexpr char OwnerA[] = "22222222-2222-4222-8222-222222222222";
    constexpr char OwnerB[] = "33333333-3333-4333-8333-333333333333";
    constexpr char WrongNonce[] = "44444444-4444-4444-8444-444444444444";

    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Json Layer(Json references = Json::array(), char const* phase = "Ready",
               char const* operation = "InitializeWritable", char const* nonce = "")
    {
        return {{"Id", LayerId}, {"Kind", "Writable"}, {"Parents", Json::array()},
            {"References", std::move(references)}, {"Phase", phase}, {"Operation", operation},
            {"OperationId", nonce}, {"LastHResult", 0}};
    }

    Catalog Fresh(Json layer = Layer())
    {
        return Catalog({{"Version", 1}, {"Revision", 7}, {"Layers", Json::array({std::move(layer)})}});
    }

    bool Rejects(auto&& action)
    {
        try { action(); return false; }
        catch (...) { return true; }
    }

    void FirstAndLastOwnerCallNativeExactlyAtBoundaries()
    {
        auto catalog = Fresh();
        auto first = catalog.BeginFilter(LayerId, OwnerA, true, false, "", 7);
        Check(first.Native, "first lease did not request native attach");
        auto item = catalog.Snapshot().at("Layers").at(0);
        Check(item.at("Phase") == "Pending" && item.at("Operation") == "AttachStorageFilter" &&
            item.at("References") == Json::array({OwnerA}) && item.at("OperationId") == first.OperationId,
            "first attach intent/owner was not published together");
        catalog.CompleteFilter(LayerId, first.OperationId, S_OK, 8);

        auto repeated = catalog.BeginFilter(LayerId, OwnerA, true, false, "", 9);
        Check(!repeated.Native && catalog.Snapshot().at("Revision") == 9,
            "same-owner acquisition was not idempotent");
        auto second = catalog.BeginFilter(LayerId, OwnerB, true, false, "", 9);
        Check(!second.Native && catalog.Snapshot().at("Revision") == 10 &&
            catalog.Snapshot().at("Layers").at(0).at("References") == Json::array({OwnerA, OwnerB}),
            "additional owner caused native attach or was not recorded");
        auto nonfinal = catalog.BeginFilter(LayerId, OwnerA, false, false, "", 10);
        Check(!nonfinal.Native && catalog.Snapshot().at("Layers").at(0).at("References") == Json::array({OwnerB}),
            "nonfinal release detached or removed the wrong owner");
        auto final = catalog.BeginFilter(LayerId, OwnerB, false, false, "", 11);
        item = catalog.Snapshot().at("Layers").at(0);
        Check(final.Native && item.at("Phase") == "Pending" && item.at("Operation") == "DetachStorageFilter" &&
            item.at("References") == Json::array({OwnerB}), "final release did not retain owner through detach intent");
        catalog.CompleteFilter(LayerId, final.OperationId, S_OK, 12);
        item = catalog.Snapshot().at("Layers").at(0);
        Check(item.at("Phase") == "Ready" && item.at("References").empty(), "successful final detach retained a lease");
    }

    void RejectForeignOwnerStaleRevisionAndWrongNonce()
    {
        auto catalog = Fresh(Layer(Json::array({OwnerA}), "Ready", "AttachStorageFilter", WrongNonce));
        auto before = catalog.Snapshot();
        Check(Rejects([&] { (void)catalog.BeginFilter(LayerId, OwnerB, false, false, "", 7); }),
            "foreign owner release was accepted");
        Check(Rejects([&] { (void)catalog.BeginFilter(LayerId, OwnerA, false, false, "", 6); }),
            "stale catalog revision was accepted");
        Check(catalog.Snapshot() == before, "rejected owner/revision requests mutated the catalog");

        auto pending = catalog.BeginFilter(LayerId, OwnerA, false, false, "", 7);
        auto afterBegin = catalog.Snapshot();
        Check(Rejects([&] { (void)catalog.BeginFilter(LayerId, OwnerA, false, true, WrongNonce, 8); }),
            "wrong recovery operation nonce was accepted");
        Check(catalog.Snapshot() == afterBegin, "rejected recovery mutated the catalog");
        Check(pending.Native, "final owner release failed to reserve detach");
    }

    void PendingAndUncertainRecoverWithDetachOnly()
    {
        auto catalog = Fresh();
        auto attach = catalog.BeginFilter(LayerId, OwnerA, true, false, "", 7);
        auto pendingBeforeRejects = catalog.Snapshot();
        Check(Rejects([&] { (void)catalog.BeginFilter(LayerId, OwnerB, false, true, attach.OperationId, 8); }),
            "foreign owner recovered a pending filter lease");
        Check(Rejects([&] { (void)catalog.BeginFilter(LayerId, OwnerA, false, true, attach.OperationId, 7); }),
            "stale revision recovered a pending filter lease");
        Check(catalog.Snapshot() == pendingBeforeRejects, "rejected pending recovery mutated the catalog");
        auto recovered = catalog.BeginFilter(LayerId, OwnerA, false, true, attach.OperationId, 8);
        auto item = catalog.Snapshot().at("Layers").at(0);
        Check(recovered.Native && recovered.OperationId != attach.OperationId &&
            item.at("Phase") == "Pending" && item.at("Operation") == "DetachStorageFilter" &&
            item.at("References") == Json::array({OwnerA}), "pending attach recovery did not reserve owner-preserving detach");
        catalog.CompleteFilter(LayerId, recovered.OperationId, S_OK, 9);
        Check(catalog.Snapshot().at("Layers").at(0).at("References").empty(),
            "successful pending recovery did not clear reference");

        auto again = catalog.BeginFilter(LayerId, OwnerB, true, false, "", 10);
        catalog.CompleteFilter(LayerId, again.OperationId, E_FAIL, 11);
        item = catalog.Snapshot().at("Layers").at(0);
        Check(item.at("Phase") == "Uncertain" && item.at("References") == Json::array({OwnerB}),
            "failed native attach did not retain uncertain owner");
        auto recovery = catalog.BeginFilter(LayerId, OwnerB, false, true, item.at("OperationId"), 12);
        Check(recovery.Native && catalog.Snapshot().at("Layers").at(0).at("Operation") == "DetachStorageFilter",
            "uncertain attach recovery did not request detach");
        catalog.CompleteFilter(LayerId, recovery.OperationId, E_FAIL, 13);
        item = catalog.Snapshot().at("Layers").at(0);
        Check(item.at("Phase") == "Uncertain" && item.at("References") == Json::array({OwnerB}),
            "failed recovery discarded uncertain owner");
        auto finalRecovery = catalog.BeginFilter(LayerId, OwnerB, false, true, item.at("OperationId"), 14);
        catalog.CompleteFilter(LayerId, finalRecovery.OperationId, S_OK, 15);
        Check(catalog.Snapshot().at("Layers").at(0).at("References").empty(),
            "successful uncertain recovery did not release owner");
    }

    void DetachedFilterHandsLayerBackToRuntime()
    {
        auto catalog = Fresh();
        auto attach = catalog.BeginFilter(LayerId, OwnerA, true, false, "", 7);
        catalog.CompleteFilter(LayerId, attach.OperationId, S_OK, 8);
        auto detach = catalog.BeginFilter(LayerId, OwnerA, false, false, "", 9);

        // The logical filter owner is still held until native detach settles.
        Check(Rejects([&] { catalog.Reference(LayerId, OwnerB, true, 10); }),
            "pending detach let a runtime use the layer");
        catalog.CompleteFilter(LayerId, detach.OperationId, E_FAIL, 10);
        Check(Rejects([&] { catalog.Reference(LayerId, OwnerB, true, 11); }),
            "failed detach let a runtime use the layer");

        auto recovery = catalog.BeginFilter(LayerId, OwnerA, false, true, detach.OperationId, 11);
        catalog.CompleteFilter(LayerId, recovery.OperationId, S_OK, 12);
        // Match container registration: take a regular reference, then pass
        // Store::Publish's validation and read the serialized catalog back.
        catalog.Reference(LayerId, OwnerB, true, 13);
        Catalog::Validate(catalog.Snapshot());
        Catalog reloaded(Json::parse(catalog.Snapshot().dump()));
        auto const& row = reloaded.Snapshot().at("Layers").at(0);
        Check(row.at("Phase") == "Ready" && row.at("Operation") == "DetachStorageFilter" &&
            row.at("OperationId") == recovery.OperationId && row.at("LastHResult") == 0 &&
            row.at("References") == Json::array({OwnerB}),
            "runtime reference or detached filter receipt was lost at publication");

        auto before = reloaded.Snapshot();
        Check(Rejects([&] { (void)reloaded.BeginFilter(LayerId, OwnerB, true, false, "", 14); }),
            "filter acquire treated a runtime reference as an active filter");
        Check(Rejects([&] { (void)reloaded.BeginFilter(LayerId, OwnerB, false, false, "", 14); }),
            "filter detach tried to release a runtime reference");
        Check(Rejects([&] { (void)reloaded.BeginFilter(LayerId, OwnerB, false, true, recovery.OperationId, 14); }),
            "filter recovery tried to consume a runtime reference");
        Check(Rejects([&] { (void)reloaded.Begin(LayerId, "Destroy", 14); }),
            "runtime layer reference did not prevent deletion");
        reloaded.Reference(LayerId, OwnerA, false, 14);
        Check(reloaded.Snapshot() == before, "guarded operations changed the runtime reference");
        reloaded.Reference(LayerId, OwnerB, false, 14);
        Catalog::Validate(reloaded.Snapshot());
        Check(reloaded.BeginFilter(LayerId, OwnerA, true, false, "", 15).Native,
            "layer did not return to normal filter acquisition after runtime release");
    }

    void GenericReferencesCannotTouchActiveFilterOwner()
    {
        auto catalog = Fresh(Layer(Json::array({OwnerA}), "Ready", "AttachStorageFilter", WrongNonce));
        auto before = catalog.Snapshot();
        Check(Rejects([&] { catalog.Reference(LayerId, OwnerA, true, 7); }),
            "generic reference acquisition impersonated active filter owner");
        Check(Rejects([&] { catalog.Reference(LayerId, OwnerA, false, 7); }),
            "generic reference release removed active filter owner");
        Check(catalog.Snapshot() == before, "generic reference rejection mutated active filter lease");
    }
}

int main()
{
    try
    {
        FirstAndLastOwnerCallNativeExactlyAtBoundaries();
        RejectForeignOwnerStaleRevisionAndWrongNonce();
        PendingAndUncertainRecoverWithDetachOnly();
        GenericReferencesCannotTouchActiveFilterOwner();
        DetachedFilterHandsLayerBackToRuntime();
        std::cout << "HCS layer filter lease catalog tests passed (5 focused cases).\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "HCS layer filter lease test failed: " << error.what() << '\n';
        return 1;
    }
}
