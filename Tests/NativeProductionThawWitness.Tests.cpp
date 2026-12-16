// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/NativeProductionHostRecovery.h"
#include <cassert>
#include <iostream>

using namespace NanaBox;
int main()
{
    const std::string witnessNonce(64,'a');
    const std::string oldEpoch="9feee0a5-6d12-4b84-88bd-54be1a6d3d46";
    const std::string newEpoch="83c965e1-8484-481a-8bfd-c256ef1b4c74";
    const std::string rawSource="{9FEEE0A5-6D12-4B84-88BD-54BE1A6D3D46}";
    using Json=nlohmann::json;
    const std::string operationId="5a5c6777-06f9-4ae3-aa54-a00899d60751";
    Json payload={{"ContinuationCapture",true},{"PausedCutConfirmed",true},{"ContinuationSaved",true},
        {"AuthorizedContinuationContent","exact continuation with saved RAM"},
        {"CreatedDisks",Json::array()},{"SourceRuntimeEpoch",rawSource}};
    Json operation={{"Id",operationId},{"Kind","Create"},{"Phase",NativeProductionAwaitingThawPhase},
        {"BaseRevision",7},{"Payload",payload}};
    assert(!ReadNativeProductionThawWitness(operation));
    operation["Payload"][NativeProductionThawWitnessKey]={{"Version",1},{"RuntimeEpoch",newEpoch},
        {"OperationNonce",witnessNonce},{"ConfigurationContent","exact running bytes"}};
    auto proof=ReadNativeProductionThawWitness(operation);
    assert(proof&&proof->SourceEpoch==oldEpoch&&proof->ContinuedEpoch==newEpoch&&proof->Configuration=="exact running bytes");
    Json catalog={{"LastOperationId",operationId},{"Revision",8}};
    assert(MatchNativeProductionThawCatalog(operation,catalog,8));
    assert(!MatchNativeProductionThawCatalog(operation,catalog,9));
    auto bad=operation;bad["BaseRevision"]=-1;
    assert(!MatchNativeProductionThawCatalog(bad,catalog,8));
    bad=operation;bad["BaseRevision"]=(std::numeric_limits<std::uint64_t>::max)();
    assert(!MatchNativeProductionThawCatalog(bad,catalog,8));
    bad=catalog;bad["LastOperationId"]="another-checkpoint";
    assert(!MatchNativeProductionThawCatalog(operation,bad,8));
    bad=operation;bad["Phase"]="SavingContinuation";
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"]["ContinuationSaved"]=false;
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"]["GuestThawConfirmed"]=true;
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"][NativeProductionThawWitnessKey]["RuntimeEpoch"]=oldEpoch;
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"][NativeProductionThawWitnessKey]["Version"]=1.0;
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"][NativeProductionThawWitnessKey]["OperationNonce"]=std::string(64,'X');
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"][NativeProductionThawWitnessKey]["Token"]="never persisted";
    assert(!ReadNativeProductionThawWitness(bad));
    bad=operation;bad["Payload"][NativeProductionThawWitnessKey]["ConfigurationContent"]="";
    assert(!ReadNativeProductionThawWitness(bad));
    Json reply={{"Observed",true},{"RuntimeEpoch",oldEpoch},{"OperationNonce",witnessNonce}};
    assert(MatchNativeProductionThawObservation(reply,*proof));
    bad=reply;bad["Observed"]=false;
    assert(!MatchNativeProductionThawObservation(bad,*proof));
    bad=reply;bad["Observed"]=1;
    assert(!MatchNativeProductionThawObservation(bad,*proof));
    bad=reply;bad["RuntimeEpoch"]=newEpoch;
    assert(!MatchNativeProductionThawObservation(bad,*proof));
    bad=reply;bad["OperationNonce"]=std::string(64,'b');
    assert(!MatchNativeProductionThawObservation(bad,*proof));
    bad=reply;bad["Unexpected"]=true;
    assert(!MatchNativeProductionThawObservation(bad,*proof));
    auto projected=InspectLostHostProductionSave(operation,rawSource,8,&catalog);
    assert(projected.at("GuestThawConfirmed")==false&&projected.at("FenceRequired")==true&&
        projected.at("LiveGuestThawWitnessAvailable")==true&&projected.at("CleanupAuthorized")==false&&
        projected.dump().find(witnessNonce)==std::string::npos);
    assert(projected.at("CatalogPublicationEvidence")=="MatchingPublication");

    auto checkObservation=[&](Json const& guest,ProductionThawObservation expected,char const* publicStatus)
    {
        auto observation=ClassifyNativeProductionThawObservation(guest,*proof);
        assert(observation==expected);
        assert(MatchNativeProductionThawObservation(guest,*proof)==(expected==ProductionThawObservation::Observed));
        auto preview=projected;
        ProjectNativeProductionThawObservation(preview,observation);
        assert(preview.at("LiveGuestThawWitnessState")==publicStatus);
        preview.erase("LiveGuestThawWitnessState");
        assert(preview==projected); // Fence, thaw, and cleanup claims are unchanged.
        assert(preview.dump().find(witnessNonce)==std::string::npos);
    };
    using Observation=ProductionThawObservation;
    checkObservation(reply,Observation::Observed,"ObservedNotRecorded");
    bad=reply;bad["Observed"]=false;
    checkObservation(bad,Observation::NotObserved,"NotObserved");
    bad["RuntimeEpoch"]=newEpoch;
    checkObservation(bad,Observation::IdentityMismatch,"IdentityMismatch");
    bad["Observed"]=true;
    checkObservation(bad,Observation::IdentityMismatch,"IdentityMismatch");
    bad=reply;bad["OperationNonce"]=std::string(64,'b');
    checkObservation(bad,Observation::IdentityMismatch,"IdentityMismatch");
    bad=reply;bad["RuntimeEpoch"]=42;
    checkObservation(bad,Observation::MalformedReply,"MalformedReply");
    bad=reply;bad["Observed"]=1;
    checkObservation(bad,Observation::MalformedReply,"MalformedReply");
    bad=reply;bad["Unexpected"]="must not echo";
    checkObservation(bad,Observation::MalformedReply,"MalformedReply");
    checkObservation(nullptr,Observation::MalformedReply,"MalformedReply");
    auto absent=InspectLostHostProductionSave(operation,rawSource,8);
    assert(absent.at("State")=="ContinuationCatalogNotVerified"&&
        absent.at("RequiredAction")=="PreserveJournalAndVerifyCatalog"&&absent.at("LiveGuestThawWitnessAvailable")==false);
    auto mismatch=catalog;
    mismatch["LastOperationId"]="different";
    auto inconsistent=InspectLostHostProductionSave(operation,rawSource,8,&mismatch);
    assert(inconsistent.at("CatalogPublicationEvidence")=="Mismatch"&&inconsistent.at("FenceRequired")==true&&
        inconsistent.at("LiveGuestThawWitnessAvailable")==false&&inconsistent.at("StoppedJournalReconcileAvailable")==false);
    auto original=operation;
    original["Payload"].erase(NativeProductionThawWitnessKey);
    auto inFlight=InspectLostHostProductionSave(original,rawSource,8,&catalog);
    assert(inFlight.at("State")=="OriginalHostContextUnavailable"&&inFlight.at("FenceRequired")==true);

    auto recorded=operation;
    recorded["Phase"]=NativeProductionThawReceiptPhase;
    auto& result=recorded["Payload"];
    result.erase(NativeProductionThawWitnessKey);
    result["GuestThawConfirmed"]=true;
    result["ThawRuntimeEpoch"]=newEpoch;
    result["ThawConfigurationContent"]="exact running bytes";
    projected=InspectLostHostProductionSave(recorded,rawSource,8,&catalog);
    auto stray=InspectLostHostProductionSave(recorded,rawSource,8,&mismatch);
    assert(stray.at("GuestThawReceiptRecorded")==true&&stray.at("GuestThawConfirmed")==false&&
        stray.at("StoppedJournalReconcileAvailable")==false&&stray.at("Terminal")==false);
    assert(projected.at("GuestThawConfirmed")==true&&projected.at("StoppedJournalReconcileAvailable")==true&&
        projected.at("LiveGuestThawWitnessAvailable")==false&&projected.at("FenceRequired")==true);

    std::cout<<"Production thaw witness policy cases passed\n";
}
