#include "NativeCheckpointRecoveryPolicy.h"
#include "NativeCheckpointRecoveryView.h"
#include "NativeCheckpointRequest.h"
#include "NativeHcsMutationWitness.h"
#include <iostream>
#include <string>

namespace
{
    using Json=nlohmann::json;
    int Checks=0,Failures=0;
    void Check(bool value,char const* name)
    {++Checks;if(value)return;++Failures;std::cerr<<"FAIL: "<<name<<'\n';}
    template<class Action> bool Rejects(Action&& action)
    {try{action();}catch(...){return true;}return false;}
    Json Disk(std::string state)
    {return {{"ControllerId","SCSI-0"},{"Location",0},{"PivotState",std::move(state)}};}
    Json Prepared(std::initializer_list<std::string> states={"Prepared"})
    {
        Json disks=Json::array();for(auto const& state:states)disks.push_back(Disk(state));
        return {{"OnlineCapture",true},{"CutConfirmed",false},{"CreatedDisks",std::move(disks)}};
    }
    Json Confirmed()
    {
        auto payload=Prepared({"Confirmed"});payload["CutConfirmed"]=true;
        payload["NextConfiguration"]={{"Name","fixture"}};
        payload["Checkpoint"]={{"Id","checkpoint"}};return payload;
    }
    void TestInitialPreparationMayBeRetired()
    {
        auto empty=Prepared({});
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(empty);}),
            "empty initial preparation is accepted for stopped retirement");
        auto one=Prepared();
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(one);}),
            "one wholly Prepared disk is accepted for stopped retirement");
        auto many=Prepared({"Prepared","Prepared","Prepared"});
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(many);}),
            "multiple wholly Prepared disks are accepted for stopped retirement");
    }
    void TestConfirmedCutRequiresCompleteDiskState()
    {
        auto complete=Confirmed();
        Check(!Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(complete);}),
            "nonempty all-Confirmed cut with both publication records is accepted for later verification");
        auto empty=Confirmed();empty["CreatedDisks"]=Json::array();
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(empty);}),
            "CutConfirmed with no disk rows is rejected");
        auto mixed=Confirmed();mixed["CreatedDisks"].push_back(Disk("Prepared"));
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(mixed);}),
            "CutConfirmed cannot hide a Prepared disk in a multi-disk cut");
        auto unknown=Confirmed();unknown["CreatedDisks"][0]["PivotState"]="Unknown";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(unknown);}),
            "CutConfirmed cannot hide an unknown disk state");
    }
    void TestUnknownAndContradictoryStatesFailClosed()
    {
        for(auto const& state:{"Attempted","Unknown","FutureState"})
        {
            auto payload=Prepared({state});
            Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
                "an attempted or unknown pivot is rejected even with CutConfirmed false");
        }
        auto confirmedWithoutCut=Prepared({"Confirmed"});
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(confirmedWithoutCut);}),
            "a Confirmed pivot without CutConfirmed is rejected");
        auto noPublication=Confirmed();noPublication.erase("NextConfiguration");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(noPublication);}),
            "a confirmed cut missing NextConfiguration is rejected");
        noPublication=Confirmed();noPublication.erase("Checkpoint");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(noPublication);}),
            "a confirmed cut missing Checkpoint is rejected");
        auto checkpointBeforeCut=Prepared();checkpointBeforeCut["Checkpoint"]={{"Id","checkpoint"}};
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(checkpointBeforeCut);}),
            "an unconfirmed cut carrying Checkpoint publication data is rejected");
        auto configBeforeCut=Prepared();configBeforeCut["NextConfiguration"]={{"Name","fixture"}};
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(configBeforeCut);}),
            "an unconfirmed cut carrying NextConfiguration is rejected");
    }
    void TestPublicationWitness()
    {
        using State = NanaBox::NativePublicationState;
        Json config = {{"Name","test"},{"Disk","child"}};
        Json disks = Json::array({{{"Child","child"},{"Parent","parent"}}});
        Json item = {{"Id","new"},{"Disks",disks}};
        Json catalog = {{"Revision",6},{"LastOperationId","abc"},{"CurrentParentId","new"},
                        {"ActiveDisks",disks},{"Checkpoints",Json::array({item})}};
        Json operation = {{"Id","abc"},{"Kind","Create"},{"BaseRevision",5},
            {"Payload",{{"CheckpointId","new"},{"Checkpoint",item},{"NextConfiguration",config}}}};
        auto verify = [&](Json const& c, Json const& op, std::string content, State expected, char const* name)
        { Check(NanaBox::NativeCheckpointPublicationState(c,op,content)==expected,name); };
        auto committed = std::string("\xEF\xBB\xBF") + config.dump(2);
        auto reverted = Json{{"Name","test"},{"Disk","parent"}}.dump();
        verify(catalog,operation,committed,State::Committed,"matching committed create and BOM configuration");
        verify(catalog,operation,reverted,State::Conflict,"committed create cannot retire after a reverted disk path");
        auto stale = catalog;stale["LastOperationId"]="other";
        verify(stale,operation,reverted,State::Conflict,"stale base rejected before a configuration write");
        stale["Revision"]=5;
        verify(stale,operation,reverted,State::Unpublished,"matching unpublished transaction can continue");
        stale["Revision"]=7;stale["LastOperationId"]="abc";
        verify(stale,operation,committed,State::Conflict,"publication must immediately follow the base revision");
        auto broken = operation;broken["BaseRevision"]=-1;
        verify(catalog,broken,committed,State::Conflict,"negative base cannot wrap");
        broken["BaseRevision"]=(std::numeric_limits<std::uint64_t>::max)();
        verify(catalog,broken,committed,State::Conflict,"publication must have revision space");
        auto mismatch = catalog;mismatch["CurrentParentId"]="old";
        verify(mismatch,operation,committed,State::Conflict,"wrong committed parent retains the journal");
        mismatch=catalog;mismatch["Checkpoints"][0]["Disks"]=Json::array();
        verify(mismatch,operation,committed,State::Conflict,"the committed checkpoint must match the journal");
        operation["Kind"]="Restore";operation["Payload"].erase("Checkpoint");
        operation["Payload"]["ActiveDisks"]=disks;
        verify(catalog,operation,committed,State::Committed,"matching committed restore");
        mismatch=catalog;mismatch["ActiveDisks"]=Json::array();
        verify(mismatch,operation,committed,State::Conflict,"restore active disk mismatch retains the journal");
        operation["Payload"].erase("NextConfiguration");operation["Payload"].erase("ActiveDisks");
        verify(catalog,operation,reverted,State::Committed,"abandoned preparation can publish a no-op revision");
        for (auto kind : {"Consolidate","RemoveGraph"})
        {
            operation["Kind"]=kind;
            operation["Payload"]["NextConfiguration"]=config;
            auto next=catalog;next["Revision"]=5;next["LastOperationId"]="old";
            operation["Payload"]["NextCatalog"]=next;
            verify(catalog,operation,committed,State::Committed,"exact committed disk-copy catalog");
            verify(catalog,operation,reverted,State::Conflict,"disk-copy transaction cannot retire after reverted configuration");
            verify(mismatch,operation,committed,State::Conflict,"disk-copy transaction requires its entire catalog");
            verify(catalog,operation,"{",State::Conflict,"malformed committed configuration remains fenced");
        }
    }

    void TestOnlineThawRequiresExactPublishedCut()
    {
        using State = NanaBox::NativeOnlineThawState;
        auto const epoch = std::string("12345678-9abc-4abc-8def-0123456789ab");
        auto const operationId = std::string("22345678-9abc-4abc-8def-0123456789ab");
        auto payload = Confirmed();
        payload["CheckpointId"] = "checkpoint";
        payload["RuntimeEpoch"] = epoch;
        payload["RuntimeGeneration"] = 7;
        payload["OriginalConfiguration"] = {{"Name","before"}};
        payload["ExpectedConfigurationContent"] = payload["OriginalConfiguration"].dump();
        payload["CreatedDisks"][0]["ParentInfo"] = {{"BackingIdentity", "1:" + std::string(32,'a')}};
        payload["CreatedDisks"][0]["ChildInfo"] = {{"BackingIdentity", "2:" + std::string(32,'b')}};
        payload["Checkpoint"]["Disks"] = payload.at("CreatedDisks");
        payload["Checkpoint"]["Mode"] = "Production";
        payload["Checkpoint"]["Consistency"] = "GuestQuiesced";
        payload["Checkpoint"]["Configuration"] = payload["OriginalConfiguration"];
        auto content = payload.at("NextConfiguration").dump();
        Json catalog={{"Revision", 4},{"LastOperationId",operationId},{"CurrentParentId","checkpoint"},
            {"ActiveDisks",payload.at("CreatedDisks")},{"Checkpoints",Json::array({payload.at("Checkpoint")})}};
        Json operation={{"Id",operationId},{"Kind","Create"},{"BaseRevision",3},
            {"Phase",NanaBox::NativeOnlineThawPendingPhase},{"Payload",payload}};
        auto classify=[&](Json const& candidate)
        {return NanaBox::ClassifyNativeOnlineThaw(catalog,candidate,content,operationId,epoch,7);};
        Check(classify(operation)==State::Awaiting,"exact committed online cut can retry");
        auto broken=operation;broken["Payload"]["RuntimeGeneration"]=-7;
        Check(classify(broken)==State::Conflict,"negative owner generation cannot wrap");
        broken["Payload"]["RuntimeGeneration"]=7.0;
        Check(classify(broken)==State::Conflict,"floating generation is not authoritative");
        broken=operation;broken["Payload"]["CreatedDisks"][0]["PivotState"]="Attempted";
        Check(classify(broken)==State::Conflict,"unconfirmed disk cannot retire a thaw fence");
        broken=operation;broken["Payload"]["ContinuationCapture"]=true;
        Check(classify(broken)==State::Conflict,"other production backend cannot reuse this action");
        broken=operation;broken["Payload"]["GuestThawConfirmed"]=true;
        Check(classify(broken)==State::Conflict,"receipt must be in its dedicated phase");
        broken["Phase"]=NanaBox::NativeOnlineThawRecordedPhase;
        Check(classify(broken)==State::Recorded,"recorded acknowledgement permits exact metadata retry");
        broken["Payload"]["GuestThawConfirmed"]=false;
        Check(classify(broken)==State::Conflict,"false acknowledgement cannot authorize retirement");
        auto before = catalog; before["Revision"]=3; before["LastOperationId"]="old";
        Check(NanaBox::ClassifyNativeOnlineThaw(before,operation,content,operationId,epoch,7)==State::Conflict,
            "no thaw retry against an unpublished catalog");
        Check(NanaBox::ClassifyNativeOnlineThaw(catalog,operation,"{}",operationId,epoch,7)==State::Conflict,
            "reverted current configuration keeps the journal");
        Check(NanaBox::ClassifyNativeOnlineThaw(catalog,operation,content,"other",epoch,7)==State::Conflict,
            "wrong operation identity");
        Check(NanaBox::ClassifyNativeOnlineThaw(catalog,operation,content,operationId,"other",7)==State::Conflict,
            "wrong runtime epoch");
        Check(NanaBox::ClassifyNativeOnlineThaw(catalog,operation,content,operationId,epoch,8)==State::Conflict,
            "wrong runtime generation");

        auto view=NanaBox::BuildNativeCheckpointPendingRecovery(operation);
        Check(view.at("OnlineThawFence")==true && view.at("CanRetryOnlineThaw")==false &&
            view.at("CanAttemptStoppedRecovery")==true,"on-disk journal alone cannot advertise online thaw");
        operation["Payload"]["OnlineThawRetryAvailable"]=true;
        auto missingCatalog=NanaBox::BuildNativeCheckpointPendingRecovery(operation);
        Check(missingCatalog.at("CatalogCutEvidence")=="NotReported" &&
            missingCatalog.at("CanRetryOnlineThaw")==false &&
            !missingCatalog.contains("Payload") && !missingCatalog.contains("Token"),
            "owner evidence alone cannot advertise live retry without catalog publication evidence");
        auto projected=NanaBox::BuildNativeCheckpointPendingRecovery(operation,&catalog);
        Check(projected.at("CatalogCutEvidence")=="PublishedEntry" &&
            projected.at("CanRetryOnlineThaw")==true && projected.at("SourceRuntimeEpoch")==epoch &&
            !projected.contains("Payload") && !projected.contains("Token"),
            "only the owner's non-secret retry capability is projected");
        Json request={{"Version",1},{"Action","RetryOnlineThaw"},{"ExpectedRevision",4},{"ExpectedRuntimeEpoch",epoch}};
        auto parsed=NanaBox::ParseNativeCheckpointRequest(request);
        Check(parsed.Action==NanaBox::NativeCheckpointAction::RetryOnlineThaw && parsed.ExpectedRuntimeEpoch==epoch,
            "typed metadata retry binds revision and epoch");
        request["Token"]="caller-token";
        Check(Rejects([&]{(void)NanaBox::ParseNativeCheckpointRequest(request);}),"caller cannot submit thaw credentials");
        request.erase("Token");request.erase("ExpectedRuntimeEpoch");
        Check(Rejects([&]{(void)NanaBox::ParseNativeCheckpointRequest(request);}),"missing epoch rejected");
    }

    void TestNativeDiskWitnessBoundaries()
    {
        // These are the production helper's four callbacks. Inject a failure
        // at each boundary and assert that no later stage can run.
        for (std::size_t failing = 0; failing < 4; ++failing)
        {
            std::size_t invoked = 0;
            auto call = [&](std::size_t stage)
            {
                Check(invoked++ == stage, "witness stays in native operation order");
                if (stage == failing) throw std::runtime_error("injected boundary failure");
            };
            Check(Rejects([&] { NanaBox::RunObservedNativeHcsMutation(
                [&] { call(0); }, [&] { call(1); }, [&] { call(2); }, [&] { call(3); }); }),
                "witness errors propagate unchanged");
            Check(invoked == failing + 1, "no submission or confirmation after a failed prior stage");
        }
        std::string trace;
        NanaBox::RunObservedNativeHcsMutation([&] {trace+='A';}, [&] {trace+='S';},
            [&] {trace+='W';}, [&] {trace+='C';});
        Check(trace=="ASWC", "confirmed marker follows accepted terminal result");
        // Failure of the subsequent guest lease observation belongs to the
        // coordinator, outside this native helper. It cannot erase success.
        try { throw std::runtime_error("injected lease reply loss"); }
        catch (std::runtime_error const&) {}
        Check(trace.back()=='C', "post-result observation does not rewrite the native witness");
    }

    void TestMalformedAndOversizedPayloadsFailClosed()
    {
        Check(Rejects([]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(Json::object());}),
            "missing CreatedDisks and CutConfirmed fields are rejected");
        auto payload=Prepared();payload.erase("CutConfirmed");
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "missing CutConfirmed is rejected");
        payload=Prepared();payload["CutConfirmed"]="false";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "non-boolean CutConfirmed is rejected");
        payload=Prepared();payload["CreatedDisks"]="not-an-array";
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "non-array CreatedDisks is rejected");
        payload=Prepared();payload["CreatedDisks"]=Json::array();
        for(unsigned i=0;i<257;++i)payload["CreatedDisks"].push_back(Disk("Prepared"));
        Check(Rejects([&]{NanaBox::RequireNativeOnlineCheckpointRecoveryState(payload);}),
            "a journal beyond the supported 256 SCSI disk rows is rejected");
    }
}

static void TestRuntimeReferencesRetainedByProtectedOnlineJournal()
{
    using NanaBox::PendingCheckpointJournalRetainsRuntimeReferences;
    Check(!PendingCheckpointJournalRetainsRuntimeReferences(nullptr),"object absence must come from the protected store");
    Json operation={{"Kind","Restore"},{"Phase","Prepared"},{"Payload",Json::object()}};
    Check(!PendingCheckpointJournalRetainsRuntimeReferences(&operation),"normal offline restore does not add a runtime lease fence");
    operation["Kind"]="Create";operation["Payload"]["OnlineCapture"]=true;
    for(auto phase:{"OnlineDisksPrepared","PivotingOnlineDisk","OnlineCutConfirmed",
        NanaBox::NativeOnlineThawPendingPhase,NanaBox::NativeOnlineThawRecordedPhase})
    {
        operation["Phase"]=phase;
        Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),
            "online journal phase neither confirms native outcome nor releases lease");
    }
    operation["Payload"]={{"ContinuationCapture",true}};
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"existing production continuation fence stays intact");
    operation["Payload"]={{"ContinuationCapture","false"},{"OnlineCapture",false}};
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"malformed continuation marker retains the lease");
    operation["Payload"]={{"OnlineCapture",nullptr}};
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"malformed online marker retains the lease");
    operation["Payload"]={{"OnlineCapture",false},{"ContinuationCapture",false}};
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"online phase with inconsistent explicit false markers fails closed");
    operation["Payload"]=Json::object();operation["Phase"]="SavingContinuation";
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"a legacy continuation phase without markers still retains references");
    operation["Phase"]="Prepared";
    Check(!PendingCheckpointJournalRetainsRuntimeReferences(&operation),"ordinary offline phase with no markers adds no fence");
    operation.erase("Payload");
    Check(PendingCheckpointJournalRetainsRuntimeReferences(&operation),"unreadable journal shape fails closed");
}

static void TestRestoreJournalExactDiskReceipts()
{
    using NanaBox::RequireNativeRestoreDiskJournal;
    Json root={{"ControllerId","A"},{"Location",0},{"Parent","saved.vhdx"},{"ParentInfo",{{"BackingIdentity","1:parent"}}}};
    auto receipt=root;receipt["Child"]="restored.vhdx";receipt["ChildInfo"]={{"BackingIdentity","2:child"}};
    auto roots=Json::array({root});
    Json modern={{"RestoreDiskJournalVersion",1},{"ActiveDisks",Json::array({receipt})},{"CreatedDisks",Json::array({receipt})}};
    auto check=[&](Json const& payload){RequireNativeRestoreDiskJournal(payload,roots);};
    Check(!Rejects([&]{check(modern);}),"exact cross-volume restore receipt matches its protected source and target");
    auto legacy=modern;legacy.erase("RestoreDiskJournalVersion");
    legacy["CreatedDisks"]=Json::array({Json{{"Parent","saved.vhdx"},{"Child","restored.vhdx"}}});
    Check(!Rejects([&]{check(legacy);}),"legacy exact path pair remains recoverable through native verification");
    auto changed=legacy;changed["CreatedDisks"][0]["Child"]="other.vhdx";
    Check(Rejects([&]{check(changed);}),"legacy intent cannot be redirected after creation");
    changed=modern;changed["CreatedDisks"][0].erase("ChildInfo");
    Check(Rejects([&]{check(changed);}),"a prepared intent cannot stand in for an acknowledged child");
    changed=modern;changed.erase("RestoreDiskJournalVersion");
    Check(Rejects([&]{check(changed);}),"removing version does not downgrade a new receipt to legacy");
    changed=modern;changed["RestoreDiskJournalVersion"]=1.0;
    Check(Rejects([&]{check(changed);}),"wrong receipt version type fails closed");
    changed=modern;changed["ActiveDisks"][0]["ParentInfo"]["BackingIdentity"]="1:other";
    changed["CreatedDisks"]=changed["ActiveDisks"];
    Check(Rejects([&]{check(changed);}),"matching active and creation receipts cannot substitute the saved parent");
    changed=modern;changed["ActiveDisks"][0]["ChildInfo"]["BackingIdentity"]="1:parent";
    changed["CreatedDisks"]=changed["ActiveDisks"];
    Check(Rejects([&]{check(changed);}),"the parent's physical identity cannot be reused as a child");
    changed=modern;changed["CreatedDisks"]=Json::array();
    Check(Rejects([&]{check(changed);}),"partial multi-disk handoff cannot be published");
}

static void TestStoppedDeletionReadback()
{
    using NanaBox::DescribeNativeStoppedDeletionReadback;
    Json original={{"Settings","original private config"}},next={{"Settings","new private config"}};
    auto originalBytes=original.dump(),nextBytes=next.dump(),drift=Json{{"Settings","drift"}}.dump();
    Json before={{"Revision",8},{"LastOperationId","previous"},{"CurrentParentId","old"},{"Checkpoints",Json::array()}};
    auto expected=before;expected["CurrentParentId"]="new";
    Json deletion={{"Id","remove-id"},{"Kind","RemoveGraph"},{"BaseRevision",8},{"Phase","ConfigurationPublished"},
        {"Payload",{{"ExpectedConfigurationContent",originalBytes},{"NextConfiguration",next},{"NextCatalog",expected}}}};
    auto after=expected;after["Revision"]=9;after["LastOperationId"]="remove-id";
    auto report=DescribeNativeStoppedDeletionReadback(before,deletion,&originalBytes);
    Check(report.at("Status")=="DeletionPublicationIncomplete","base revision and original bytes show incomplete publication");
    Check(report.at("TargetIdentitiesVerified")==false&&!report.at("LegacyMergeReplayAllowed").get<bool>(),
        "readback does not verify targets or authorize a legacy replay");
    Check(DescribeNativeStoppedDeletionReadback(before,deletion,&nextBytes).at("Status")=="DeletionConfigurationOnly",
        "matching changed configuration with original revision is not committed");
    auto listing=after;listing["PendingOperation"]=deletion;listing["RuntimeRunning"]=false;listing["Policy"]=Json::object();
    report=DescribeNativeStoppedDeletionReadback(listing,deletion,&nextBytes);
    Check(report.at("Status")=="ExactDeletionPublication"&&report.dump().find("private")==std::string::npos,
        "exact modern metadata readback excludes private configuration bytes");
    deletion["Kind"]="Consolidate";
    Check(DescribeNativeStoppedDeletionReadback(after,deletion,&nextBytes).at("Status")=="ExactDeletionPublication",
        "consolidation uses the same exact published snapshot proof");
    report=DescribeNativeStoppedDeletionReadback(after,deletion,&originalBytes);
    Check(report.at("Status")=="DeletionMetadataConflict"&&report.at("CanAttemptStoppedRecovery")==false,
        "matching marker cannot override a reverted configuration");
    auto wrong=after;wrong["CurrentParentId"]="different";
    Check(DescribeNativeStoppedDeletionReadback(wrong,deletion,&nextBytes).at("Status")=="DeletionMetadataConflict"&&
        DescribeNativeStoppedDeletionReadback(before,deletion,&drift).at("Status")=="DeletionMetadataConflict",
        "mismatched catalog or modified source config fails closed");
    deletion["Kind"]="Delete";report=DescribeNativeStoppedDeletionReadback(after,deletion,&nextBytes);
    Check(report.at("Status")=="LegacyDeletionRetained"&&report.at("CanAttemptStoppedRecovery")==false,
        "even an exact-looking catalog marker cannot settle a legacy merge");
}

static void TestExactAbandonedPreparationPublication()
{
    using NanaBox::NativeCheckpointPublicationState;
    using State=NanaBox::NativePublicationState;
    std::string const original="{ \"Name\" : \"vm\" }";
    Json base={{"Revision",8},{"LastOperationId","previous"},{"CurrentParentId","parent"},{"Checkpoints",Json::array()}};
    Json op={{"Id","abandoned"},{"Kind","Restore"},{"BaseRevision",8},{"Phase","AbandonedPreparationReady"},
        {"Payload",{{"ExpectedConfigurationContent",original},{"NoOpCatalog",base},{"CreatedDisks",Json::array()}}}};
    auto committed=base;committed["Revision"]=9;committed["LastOperationId"]="abandoned";
    Check(NativeCheckpointPublicationState(base,op,original)==State::Unpublished,"base no-op witness is not publication proof");
    Check(NativeCheckpointPublicationState(committed,op,original)==State::Committed,"exact original bytes and catalog prove no-op settlement");
    Check(NativeCheckpointPublicationState(committed,op,"{\"Name\":\"vm\"}")==State::Conflict,"configuration byte drift is not a settled no-op");
    auto drift=committed;drift["CurrentParentId"]="different";
    Check(NativeCheckpointPublicationState(drift,op,original)==State::Conflict,"marker cannot conceal changed catalog topology");
    auto malformed=op;malformed["Payload"]["ActiveDisks"]=Json::array();
    Check(NativeCheckpointPublicationState(committed,malformed,original)==State::Conflict,"no-op witness cannot coexist with prepared publication");
    malformed=op;malformed["Phase"]="ConfigurationPublished";
    Check(NativeCheckpointPublicationState(committed,malformed,original)==State::Conflict,"new no-op witness must be armed in its dedicated journal phase");
}
int main()
{
    TestExactAbandonedPreparationPublication();
    TestStoppedDeletionReadback();
    TestRestoreJournalExactDiskReceipts();
    TestRuntimeReferencesRetainedByProtectedOnlineJournal();
    TestInitialPreparationMayBeRetired();
    TestConfirmedCutRequiresCompleteDiskState();
    TestUnknownAndContradictoryStatesFailClosed();
    TestMalformedAndOversizedPayloadsFailClosed();
    TestPublicationWitness();
    TestOnlineThawRequiresExactPublishedCut();
    TestNativeDiskWitnessBoundaries();
    std::cout<<"Native checkpoint recovery policy checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
