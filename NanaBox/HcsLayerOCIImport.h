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
        if (!journal.is_object() || (journal.size() != 16 && !(journal.size() == 17 && journal.contains("HelperExit"))) || journal.at("Version") != 1 || journal.at("LayerId") != id ||
            journal.at("OperationId") != nonce || journal.at("Parents") != selected.at("Parents") ||
            journal.at("HelperProtocol") != 1 || journal.at("HcsshimVersion") != "v0.13.0" ||
            !journal.at("ParentWitnesses").is_array() || journal.at("ParentWitnesses").size() != selected.at("Parents").size())
            throw winrt::hresult_access_denied();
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
            catalog.CompleteRecoveredOCIImport(id, nonce, revision); store.Publish(catalog);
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
    std::vector<winrt::handle> parentPins; Json witnesses = Json::array();
    for (auto const& value : parentInput)
    {
        auto parent = CanonicalNativeCheckpointId(value.get<std::string>());
        if (!unique.emplace(parent).second) throw winrt::hresult_invalid_argument();
        Json selected;
        for (auto const& row : catalog.Snapshot().at("Layers")) if (row.at("Id") == parent) selected = row;
        if (selected.is_null() || selected.at("Kind") != "ReadOnly" || selected.at("Phase") != "Ready" || selected.at("Parents") != Json(parents))
            throw winrt::hresult_invalid_argument(L"Select the complete immutable parent chain from lowest to highest layer.");
        RequireBaseOSLayerReadable(store, parent);
        CheckpointMaintenance::RequireDirectoryAllowed(store.LayerPath(parent).wstring());
        auto witness = store.ReadWitness(parent); parentPins.push_back(store.PinOwnedDirectory(witness));
        witnesses.push_back(witness); parents.push_back(parent);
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
    store.Publish(catalog); store.WriteMetadata(journalPath, journal);
    auto publish = [&](char const* stage)
    {
        auto current = Unsigned(journal.at("StageRevision"));
        if (current == UINT64_MAX) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        journal["StageRevision"] = current + 1; journal["Stage"] = stage;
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
