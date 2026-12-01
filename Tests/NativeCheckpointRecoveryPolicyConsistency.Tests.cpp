#include "NativeCheckpointRecoveryView.h"
#include "NativeCheckpointRecoveryPolicy.h"
#include <iostream>
#include <stdexcept>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0;
    int Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (value) return;
        ++Failures;
        std::cerr << "FAIL: " << name << '\n';
    }
    template<class Action>
    bool Rejects(Action&& action)
    {
        try { action(); }
        catch (...) { return true; }
        return false;
    }
    Json PreparedPayload(Json cutConfirmed)
    {
        return {{"OnlineCapture", true}, {"CutConfirmed", std::move(cutConfirmed)},
            {"CreatedDisks", Json::array({Json{{"ControllerId", "SCSI-0"}, {"Location", 0},
                {"PivotState", "Prepared"},
                {"ParentInfo", {{"BackingIdentity", "1234:0123456789abcdef0123456789abcdef"}}}}})}};
    }
    Json Operation(Json payload)
    {
        return {{"Kind", "Create"}, {"Phase", "Prepared"}, {"Payload", std::move(payload)}};
    }
    Json ConfirmedPayload()
    {
        auto payload = PreparedPayload(true);
        auto disk = payload.at("CreatedDisks").at(0);
        disk["PivotState"] = "Confirmed";
        disk["ChildInfo"] = {{"BackingIdentity", "1234:1123456789abcdef0123456789abcdef"}};
        payload["CreatedDisks"] = Json::array({disk});
        payload["OriginalConfiguration"] = {{"Name", "fixture"}};
        payload["NextConfiguration"] = {{"Name", "fixture"}};
        payload["ExpectedConfigurationContent"] = "fixture-config";
        payload["CheckpointId"] = "checkpoint-1";
        payload["Checkpoint"] = {{"Id", "checkpoint-1"}, {"Mode", "Production"},
            {"Consistency", "GuestQuiesced"}, {"Configuration", {{"Name", "fixture"}}},
            {"Disks", payload.at("CreatedDisks")}};
        return payload;
    }
    void CheckBlockedByBoth(Json const& payload, char const* name)
    {
        auto view = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(payload));
        bool gateRejected = Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload); });
        Check(gateRejected, name);
        Check(view.at("Status") == "InvalidJournal" && view.at("CanAttemptStoppedRecovery") == false,
            "listing blocks the same malformed state rejected by the backend gate");
    }
}

int main()
{
    try
    {
        auto valid = PreparedPayload(false);
        auto validView = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(valid));
        bool validGatePassed = !Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(valid); });
        Check(validView.at("CanAttemptStoppedRecovery") == true && validGatePassed,
            "valid Prepared/no-cut input is enabled by projection and accepted by backend gate");

        auto confirmed = ConfirmedPayload();
        auto confirmedView = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(confirmed));
        bool confirmedGatePassed = !Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(confirmed); });
        Check(confirmedView.at("CanAttemptStoppedRecovery") == true && confirmedGatePassed,
            "valid Confirmed/cut input is enabled by projection and accepted by backend gate");

        auto trueWithPrepared = PreparedPayload(true);
        CheckBlockedByBoth(trueWithPrepared, "backend gate rejects CutConfirmed=true before any disk is Confirmed");

        auto malformed = PreparedPayload("false");
        auto malformedView = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(malformed));
        bool malformedGateRejected = Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(malformed); });
        Check(malformedGateRejected, "backend gate rejects non-Boolean CutConfirmed");
        Check(malformedView.at("Status") == "InvalidJournal" && malformedView.at("CanAttemptStoppedRecovery") == false,
            "projection marks string CutConfirmed as invalid and blocks recovery");

        auto nullCut = PreparedPayload(nullptr);
        CheckBlockedByBoth(nullCut, "backend gate rejects null CutConfirmed");
        auto missingCut = PreparedPayload(false);
        missingCut.erase("CutConfirmed");
        CheckBlockedByBoth(missingCut, "backend gate rejects missing CutConfirmed");
        auto integerCut = PreparedPayload(0);
        CheckBlockedByBoth(integerCut, "backend gate rejects integer CutConfirmed");

        auto conflictingPublication = PreparedPayload(false);
        conflictingPublication["NextConfiguration"] = {{"Name", "fixture"}};
        CheckBlockedByBoth(conflictingPublication, "backend gate rejects publication fields before a confirmed cut");

        auto unknownPivot = PreparedPayload(false);
        unknownPivot["CreatedDisks"][0]["PivotState"] = "FutureState";
        auto unknownView = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(unknownPivot));
        bool unknownGateRejected = Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(unknownPivot); });
        Check(unknownGateRejected && unknownView.at("Status") == "InvalidJournal" &&
            unknownView.at("CanAttemptStoppedRecovery") == false && unknownView.at("Disks")[0][2] == "Unknown",
            "unknown pivot is blocked by both helpers while per-disk diagnosis remains visible");

        auto mixed = ConfirmedPayload();
        auto preparedDisk = PreparedPayload(false).at("CreatedDisks").at(0);
        preparedDisk["ControllerId"] = "SCSI-1";
        preparedDisk["Location"] = 1;
        mixed["CreatedDisks"].push_back(preparedDisk);
        mixed["Checkpoint"]["Disks"].push_back(preparedDisk);
        auto mixedView = NanaBox::BuildNativeCheckpointPendingRecovery(Operation(mixed));
        bool mixedGateRejected = Rejects([&] { NanaBox::RequireNativeOnlineCheckpointRecoveryState(mixed); });
        Check(mixedGateRejected && mixedView.at("Status") == "InvalidJournal" &&
            mixedView.at("CanAttemptStoppedRecovery") == false && mixedView.at("Disks").size() == 2,
            "mixed Confirmed/Prepared cut is blocked by both helpers and retains both disk rows");
    }
    catch (std::exception const& error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED: " << error.what() << '\n';
    }
    std::cout << "Native checkpoint recovery policy consistency checks: " << Checks << " checks, "
        << Failures << " failures\n";
    return Failures ? 1 : 0;
}
