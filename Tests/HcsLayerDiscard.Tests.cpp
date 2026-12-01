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
    constexpr char const* diskId = "11111111-1111-4111-8111-111111111111";
    constexpr char const* parentId = "22222222-2222-4222-8222-222222222222";
    constexpr char const* childId = "33333333-3333-4333-8333-333333333333";
    constexpr char const* operationId = "44444444-4444-4444-8444-444444444444";
    constexpr char const* otherOperationId = "55555555-5555-4555-8555-555555555555";

    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Json Layer(char const* id, char const* kind, char const* phase, char const* operation,
               char const* operationNonce, Json parents = Json::array(), Json refs = Json::array())
    {
        return {{"Id", id}, {"Kind", kind}, {"Parents", std::move(parents)},
                {"References", std::move(refs)}, {"Phase", phase}, {"Operation", operation},
                {"OperationId", operationNonce}, {"LastHResult", 0}};
    }

    Catalog FailedDisk(char const* operation = "FormatWritableVhd", char const* phase = "Uncertain")
    {
        return Catalog({{"Version", 1}, {"Revision", 9}, {"Layers", Json::array({
            Layer(diskId, "Writable", phase, operation, operationId)})}});
    }

    void ValidDiscardAdvancesRevisionAndReplacesNonce()
    {
        auto catalog = FailedDisk();
        auto nonce = catalog.BeginDiscard(diskId, operationId, 9);
        auto const& item = catalog.Snapshot().at("Layers").at(0);
        Check(catalog.Snapshot().at("Revision") == 10, "discard did not advance the revision");
        Check(item.at("Phase") == "Pending" && item.at("Operation") == "Destroy",
              "discard did not publish a pending destroy");
        Check(item.at("OperationId") == nonce && nonce != operationId,
              "discard did not replace the operation nonce");
    }

    void RejectWithoutMutation(Catalog catalog, char const* expectedNonce, std::uint64_t revision,
                               char const* label)
    {
        auto before = catalog.Snapshot();
        bool rejected = false;
        try { (void)catalog.BeginDiscard(diskId, expectedNonce, revision); }
        catch (...) { rejected = true; }
        Check(rejected, label);
        Check(catalog.Snapshot() == before, "rejected discard mutated catalog state");
    }

    void RejectStaleAndWrongOperationNonce()
    {
        RejectWithoutMutation(FailedDisk(), otherOperationId, 9, "wrong operation nonce was accepted");
        RejectWithoutMutation(FailedDisk(), operationId, 8, "stale revision was accepted");
    }

    void RejectReadyAndNonScratchRecords()
    {
        RejectWithoutMutation(FailedDisk("FormatWritableVhd", "Ready"), operationId, 9,
                              "ready disk was accepted for discard");
        auto readonly = Catalog({{"Version", 1}, {"Revision", 9}, {"Layers", Json::array({
            Layer(diskId, "ReadOnly", "Uncertain", "Destroy", operationId)})}});
        RejectWithoutMutation(std::move(readonly), operationId, 9, "read-only layer was accepted for discard");
        RejectWithoutMutation(FailedDisk("InitializeWritable"), operationId, 9,
                              "non-scratch operation was accepted for discard");
    }

    void RejectReferencesParentsAndLiveChildren()
    {
        auto referenced = Catalog({{"Version", 1}, {"Revision", 9}, {"Layers", Json::array({
            Layer(diskId, "Writable", "Uncertain", "CreateVirtualDisk", operationId,
                  Json::array(), Json::array({parentId}))})}});
        RejectWithoutMutation(std::move(referenced), operationId, 9, "referenced disk was accepted for discard");

        auto parented = Catalog({{"Version", 1}, {"Revision", 9}, {"Layers", Json::array({
            Layer(parentId, "ReadOnly", "Ready", "Import", otherOperationId),
            Layer(diskId, "Writable", "Uncertain", "CreateVirtualDisk", operationId,
                  Json::array({parentId}))})}});
        RejectWithoutMutation(std::move(parented), operationId, 9, "parented disk was accepted for discard");

        auto child = Catalog({{"Version", 1}, {"Revision", 9}, {"Layers", Json::array({
            Layer(diskId, "Writable", "Uncertain", "CreateVirtualDisk", operationId),
            Layer(childId, "ReadOnly", "Ready", "Import", otherOperationId,
                  Json::array({diskId}))})}});
        auto before = child.Snapshot();
        bool rejected = false;
        try { (void)child.BeginDiscard(diskId, operationId, 9); }
        catch (...) { rejected = true; }
        Check(rejected, "disk with a live child was accepted for discard");
        Check(child.Snapshot() == before, "child-protected discard mutated catalog state");
    }
}

int main()
{
    try
    {
        ValidDiscardAdvancesRevisionAndReplacesNonce();
        RejectStaleAndWrongOperationNonce();
        RejectReadyAndNonScratchRecords();
        RejectReferencesParentsAndLiveChildren();
        std::cout << "HCS layer discard catalog checks passed.\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
