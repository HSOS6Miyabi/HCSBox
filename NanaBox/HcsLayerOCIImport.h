// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerOCIHelper.h"

namespace NanaBox::HcsLayers
{
inline nlohmann::json ExecuteOCIImport(nlohmann::json const& input)
{
    using Json = nlohmann::json;
    if (!input.is_object() || input.dump().size() > 65536 || Unsigned(input.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = input.at("Action").get<std::string>();
    bool reconcile = action == "HcsLayerReconcileOCIImport";
    if (!reconcile && action != "HcsLayerImportOCI") throw winrt::hresult_invalid_argument();
    for (auto const& [key, field] : input.items())
        if (key != "Version" && key != "Action" && key != "ExpectedRevision" && key != "Confirmed" &&
            !(reconcile && (key == "Id" || key == "ExpectedOperationId")) &&
            !(!reconcile && (key == "Parents" || key == "SourceArchive" || key == "SourceDigest")))
            throw winrt::hresult_invalid_argument();
    if (!input.at("Confirmed").is_boolean() || !input.at("Confirmed").get<bool>())
        throw winrt::hresult_invalid_argument(L"Confirm importing the selected Windows OCI layer and its privileged metadata.");
    HostCpuGroups::RequireAdministrator();
    Store store; auto catalog = store.Read();
    auto revision = Unsigned(input.at("ExpectedRevision"));
    if (revision != Unsigned(catalog.Snapshot().at("Revision")))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if (reconcile)
    {
        auto id = CanonicalNativeCheckpointId(input.at("Id").get<std::string>());
        auto nonce = CanonicalNativeCheckpointId(input.at("ExpectedOperationId").get<std::string>());
        Json selected;
        for (auto const& row : catalog.Snapshot().at("Layers")) if (row.at("Id") == id) selected = row;
        if (selected.is_null() || selected.at("Kind") != "ReadOnly" || selected.at("Operation") != "ImportOCI" || selected.at("OperationId") != nonce ||
            (selected.at("Phase") != "Pending" && selected.at("Phase") != "Uncertain" && selected.at("Phase") != "Ready")) throw winrt::hresult_access_denied();
        bool alreadyReady = selected.at("Phase") == "Ready";
        if (!alreadyReady && !selected.at("References").empty()) throw winrt::hresult_access_denied();
        auto journalPath = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(nonce)) + L".json");
        auto journal = Json::parse(RuntimeStorage::ReadProtectedText(journalPath, 65536));
        auto expectedJournalSize = 16U + (journal.contains("HelperExit") ? 1U : 0U) + (journal.contains("OpaqueLease") ? 1U : 0U);
        if (!journal.is_object() || journal.size() != expectedJournalSize || journal.at("Version") != 1 || journal.at("LayerId") != id ||
            journal.at("OperationId") != nonce || journal.at("Parents") != selected.at("Parents") ||
            journal.at("HelperProtocol") != 1 || journal.at("HcsshimVersion") != "v0.13.0" ||
            !journal.at("ParentWitnesses").is_array() || journal.at("ParentWitnesses").size() != selected.at("Parents").size())
            throw winrt::hresult_access_denied();
        if (journal.contains("OpaqueLease"))
        {
            auto const& lease = journal.at("OpaqueLease");
            if (!lease.is_object() || lease.size() != 5 || lease.at("Version") != 1 ||
                (lease.at("Phase") != "Intent" && lease.at("Phase") != "Completed") ||
                !lease.at("ParentSnapshots").is_array() || lease.at("ParentSnapshots").size() < selected.at("Parents").size() || lease.at("ParentSnapshots").size() > 4096)
                throw winrt::hresult_access_denied();
            for (std::size_t index = 0; index < selected.at("Parents").size(); ++index)
                if (lease.at("ParentSnapshots").at(index).at("Id") != selected.at("Parents").at(index))
                    throw winrt::hresult_access_denied();
            if (!lease.at("Workspace").is_null())
            {
                auto expectedPath = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(nonce)) + L".work");
                if (lease.at("Workspace").size() != 2 || lease.at("Workspace").at("Path") != winrt::to_string(expectedPath.wstring()))
                    throw winrt::hresult_access_denied();
                LegacyCatalog::Identity(lease.at("Workspace").at("Identity"));
                LegacyCatalog::Identity(lease.at("LockIdentity"));
            }
        }
        auto stage = journal.at("Stage").get<std::string>();
        if (stage != "Reserved" && stage != "DirectoryReady" && stage != "ImportIntent" && stage != "HelperStarted" &&
            stage != "HelperExited" && stage != "Completed" && stage != "Uncertain") throw winrt::hresult_access_denied();
        if (Unsigned(journal.at("StageRevision")) == 0 || Unsigned(journal.at("StageRevision")) == UINT64_MAX ||
            Unsigned(journal.at("LastHResult")) > UINT32_MAX || Unsigned(journal.at("ProcessId")) > MAXDWORD ||
            (Unsigned(journal.at("ProcessId")) == 0) != (Unsigned(journal.at("ProcessCreationTime")) == 0))
            throw winrt::hresult_access_denied();
        auto sourceDigest = journal.at("SourceDigest").get<std::string>();
        if (sourceDigest.size() != 71 || sourceDigest.compare(0, 7, "sha256:") ||
            sourceDigest.find_first_not_of("0123456789abcdef", 7) != sourceDigest.npos) throw winrt::hresult_access_denied();
        LegacyCatalog::Identity(journal.at("SourceIdentity"));
        if (journal.at("ReceiptIdentity") == "" || journal.at("DirectoryWitness").is_null())
            return {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(E_PENDING)},
                {"LayerId", id}, {"OperationId", nonce}, {"ResourcesRetained", true}, {"ReplayAllowed", false}};
        LegacyCatalog::Identity(journal.at("ReceiptIdentity"));
        LegacyCatalog::Witness(journal.at("DirectoryWitness"), id);
        if (store.ReadWitness(id) != journal.at("DirectoryWitness")) throw winrt::hresult_access_denied();
        std::vector<winrt::handle> pins; pins.push_back(store.PinOwnedDirectory(journal.at("DirectoryWitness")));
        for (std::size_t index = 0; index < journal.at("ParentWitnesses").size(); ++index)
        {
            auto const& witness = journal.at("ParentWitnesses").at(index);
            auto parent = selected.at("Parents").at(index).get<std::string>();
            LegacyCatalog::Witness(witness, parent);
            if (store.ReadWitness(parent) != witness) throw winrt::hresult_access_denied();
            RequireBaseOSLayerReadable(store, parent); pins.push_back(store.PinOwnedDirectory(witness));
        }
        HRESULT result = E_PENDING; Json receipt;
        try
        {
            receipt = OCIReceipt(store, journal);
            DWORD exit = 0;
            bool terminal = false;
            if (journal.contains("HelperExit"))
            {
                auto const& proof = journal.at("HelperExit");
                if (!proof.is_object() || proof.size() != 3 || Unsigned(journal.at("ProcessId")) == 0 ||
                    proof.at("ProcessId") != journal.at("ProcessId") ||
                    proof.at("ProcessCreationTime") != journal.at("ProcessCreationTime") ||
                    Unsigned(proof.at("ExitCode")) > MAXDWORD) throw winrt::hresult_access_denied();
                exit = static_cast<DWORD>(Unsigned(proof.at("ExitCode"))); terminal = true;
            }
            else if (TryOCIProcessExit(journal, exit))
            {
                journal["HelperExit"] = OCIExitProof(journal, exit);
                journal["StageRevision"] = Unsigned(journal.at("StageRevision")) + 1;
                store.WriteMetadata(journalPath, journal);
                if (Json::parse(RuntimeStorage::ReadProtectedText(journalPath, 65536)) != journal)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                terminal = true;
            }
            if (terminal)
            {
                result = receipt.at("Success").get<bool>() ? S_OK : static_cast<HRESULT>(Unsigned(receipt.at("HResult")));
                if (exit != 0 && SUCCEEDED(result)) result = E_FAIL;
            }
        }
        catch (...) { result = Mile::WinRT::ToHResultError().code(); }
        if (SUCCEEDED(result) && !alreadyReady)
        {
            FlushOCIReceipt(store, journal);
            if (journal.contains("OpaqueLease"))
            {
                catalog.LeaseOCIParents(journal.at("OpaqueLease").at("ParentSnapshots"), nonce, false,
                    Unsigned(catalog.Snapshot().at("Revision"))); store.Publish(catalog);
                journal["OpaqueLease"]["Phase"] = "Completed";
                // Every parent is restored only after terminal exit + success
                // receipt. The private workspace stays retained, never deleted.
            }
            catalog.CompleteRecoveredOCIImport(id, nonce, Unsigned(catalog.Snapshot().at("Revision"))); store.Publish(catalog);
            journal["Stage"] = "Completed"; journal["LastHResult"] = 0;
            auto stageRevision = Unsigned(journal.at("StageRevision"));
            if (stageRevision == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
            journal["StageRevision"] = stageRevision + 1; store.WriteMetadata(journalPath, journal);
        }
        return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
            {"LayerId", id}, {"OperationId", nonce}, {"ResourcesRetained", true}, {"ReplayAllowed", false},
            {"UtilityVMProcessed", receipt.is_object() && receipt.value("UtilityVMProcessed", false)},
            {"UtilityVMTemplateIdentity", receipt.is_object() ? receipt.value("UtilityVMTemplateIdentity", std::string()) : std::string()},
            {"Catalog", catalog.Snapshot()}};
    }
    auto archive = CheckpointArtifacts::Canonical(Folder(input.at("SourceArchive")));
    store.ValidateExternalFolder(archive);
    CheckpointMaintenance::RequireFileAllowed(archive);
    auto digest = input.at("SourceDigest").get<std::string>();
    if (digest.size() != 71 || digest.compare(0, 7, "sha256:") ||
        digest.find_first_not_of("0123456789abcdef", 7) != digest.npos) throw winrt::hresult_invalid_argument();
    auto const& parentInput = input.at("Parents");
    if (!parentInput.is_array() || parentInput.size() > 128) throw winrt::hresult_invalid_argument();
    std::vector<std::string> parents; std::set<std::string> unique;
    std::vector<winrt::handle> parentPins; Json witnesses = Json::array(), opaqueParents = Json::array();
    for (auto const& value : parentInput)
    {
        auto parent = CanonicalNativeCheckpointId(value.get<std::string>());
        if (!unique.emplace(parent).second) throw winrt::hresult_invalid_argument();
        Json selected;
        for (auto const& row : catalog.Snapshot().at("Layers")) if (row.at("Id") == parent) selected = row;
        if (selected.is_null() || selected.at("Kind") != "ReadOnly" || selected.at("Phase") != "Ready" || selected.at("Parents") != Json(parents))
            throw winrt::hresult_invalid_argument(L"Select the complete immutable parent chain from lowest to highest layer.");
        if (!selected.at("References").empty()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        RequireBaseOSUnreferenced(store, parent, false);
        OverlayCatalog::Read(store).RequireUnreferenced(parent, false);
        LegacyCatalog::Read(store).RequireUnreferenced(parent, false);
        opaqueParents.push_back(selected);
        RequireBaseOSLayerReadable(store, parent);
        CheckpointMaintenance::RequireDirectoryAllowed(store.LayerPath(parent).wstring());
        auto witness = store.ReadWitness(parent); parentPins.push_back(store.PinOwnedDirectory(witness));
        witnesses.push_back(witness); parents.push_back(parent);
    }
    // An immutable parent's descendants may still have active native users.
    // Do not export any member of such a chain, even if the parent itself has
    // no direct reference. Store's deny-share lock serializes these checks.
    auto affectedIds = unique;
    for (auto const& row : catalog.Snapshot().at("Layers"))
    {
        if (row.at("Phase") == "Deleted") continue;
        bool descendant = false;
        for (auto const& parent : row.at("Parents"))
            if (affectedIds.count(parent.get<std::string>())) descendant = true;
        if (!descendant || unique.count(row.at("Id").get<std::string>())) continue;
        auto descendantId = row.at("Id").get<std::string>();
        if (row.at("Phase") != "Ready" || row.at("Kind") != "ReadOnly" || !row.at("References").empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        RequireBaseOSUnreferenced(store, descendantId, false);
        OverlayCatalog::Read(store).RequireUnreferenced(descendantId, false);
        LegacyCatalog::Read(store).RequireUnreferenced(descendantId, false);
        // Lease every immutable descendant too: after a helper failure an
        // otherwise Ready child must not acquire consumers over this parent.
        opaqueParents.push_back(row);
        // Catalog order is topological; propagate through direct-only edges.
        affectedIds.emplace(descendantId);
    }
    // Trusted helper/source preflight precedes catalog reservation and mutation.
    OCIHelper helper(store, archive);
    auto id = catalog.Create("ReadOnly", parents, "ImportOCI", revision);
    std::string nonce;
    for (auto const& row : catalog.Snapshot().at("Layers")) if (row.at("Id") == id) nonce = row.at("OperationId").get<std::string>();
    auto journalPath = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(nonce)) + L".json");
    Json journal{{"Version", 1}, {"LayerId", id}, {"OperationId", nonce}, {"SourceIdentity", helper.SourceIdentity()},
        {"SourceDigest", digest}, {"Parents", parents}, {"ParentWitnesses", witnesses}, {"DirectoryWitness", nullptr},
        {"ReceiptIdentity", ""}, {"ProcessId", 0}, {"ProcessCreationTime", 0}, {"Stage", "Reserved"},
        {"StageRevision", 1}, {"LastHResult", 0}, {"HelperProtocol", 1}, {"HcsshimVersion", "v0.13.0"}};
    journal["OpaqueLease"] = {{"Version", 1}, {"Phase", "Intent"}, {"ParentSnapshots", opaqueParents},
        {"Workspace", nullptr}, {"LockIdentity", ""}};
    // The original admission/journal cap also applies to export lease snapshots.
    // A very deep chain may exceed it; reject before publishing native intent.
    if (journal.dump().size() > 65536) throw winrt::hresult_invalid_argument();
    store.Publish(catalog); store.WriteMetadata(journalPath, journal);
    catalog.LeaseOCIParents(opaqueParents, nonce, true, Unsigned(catalog.Snapshot().at("Revision")));
    store.Publish(catalog);
    auto publish = [&](char const* stage)
    {
        auto current = Unsigned(journal.at("StageRevision"));
        if (current == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        journal["StageRevision"] = current + 1; journal["Stage"] = stage;
        if (journal.dump().size() > 65536) throw winrt::hresult_invalid_argument();
        store.WriteMetadata(journalPath, journal);
        if (Json::parse(RuntimeStorage::ReadProtectedText(journalPath, 65536)) != journal)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    };
    HRESULT result = E_FAIL; Json receipt;
    try
    {
        journal["DirectoryWitness"] = store.CreateOwnedDirectory(id); publish("DirectoryReady");
        CheckpointMaintenance::RequireDirectoryAllowed(store.LayerPath(id).wstring());
        result = helper.Run(store, journal, publish, receipt);
        auto pin = store.PinOwnedDirectory(journal.at("DirectoryWitness"));
        if (SUCCEEDED(result))
        {
            // Run returns success only after the owned process is terminal and
            // its receipt and content proof have been validated.
            catalog.LeaseOCIParents(opaqueParents, nonce, false, Unsigned(catalog.Snapshot().at("Revision")));
            store.Publish(catalog); journal["OpaqueLease"]["Phase"] = "Completed";
        }
    }
    catch (...) { result = Mile::WinRT::ToHResultError().code(); }
    journal["LastHResult"] = static_cast<std::uint32_t>(result); publish(SUCCEEDED(result) ? "Completed" : "Uncertain");
    catalog.Complete(id, nonce, result, false, Unsigned(catalog.Snapshot().at("Revision"))); store.Publish(catalog);
    return {{"Version", 1}, {"Success", SUCCEEDED(result)}, {"HResult", static_cast<std::uint32_t>(result)},
        {"LayerId", id}, {"OperationId", nonce}, {"ResourcesRetained", true}, {"ReplayAllowed", false},
        {"Pipeline", "Microsoft.hcsshim/ociwclayer@v0.13.0"},
        {"UtilityVMProcessed", receipt.is_object() && receipt.value("UtilityVMProcessed", false)},
        {"UtilityVMTemplateIdentity", receipt.is_object() ? receipt.value("UtilityVMTemplateIdentity", std::string()) : std::string()},
        {"Catalog", catalog.Snapshot()}};
}
} // namespace NanaBox::HcsLayers
