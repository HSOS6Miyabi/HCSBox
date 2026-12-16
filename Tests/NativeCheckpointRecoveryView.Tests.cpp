#include "NativeCheckpointListing.h"
#include "NativeCheckpointStateCapability.h"
#include "CheckpointArtifactRequest.h"
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
    using Json=nlohmann::json;
    int Checks=0,Failures=0;
    void Check(bool value,char const* name)
    {
        ++Checks;if(value)return;++Failures;std::cerr<<"FAIL: "<<name<<'\n';
    }
    template<class Action>bool Rejects(Action&& action)
    {try{action();}catch(...){return true;}return false;}
    Json Disk(std::string state="Confirmed",std::string suffix="1")
    {
        return {{"ControllerId","SCSI-0"},{"Location",0},{"PivotState",std::move(state)},
            {"Parent","C:\\private\\parent.vhdx"},{"Child","C:\\private\\child.vhdx"},
            {"ParentInfo",{{"BackingIdentity","1234:0123456789abcdef0123456789abcdef"}}},
            {"ChildInfo",{{"BackingIdentity","1234:1123456789abcdef0123456789abcdef"}}},
            {"GuestToken","guest-secret-"+suffix}};
    }
    Json ValidOperation()
    {
        auto disks=Json::array({Disk()});
        return {{"Id","operation-id-private"},{"Kind","Create"},{"Phase","OnlineCutConfirmed"},{"BaseRevision",7},
            {"RuntimeEpoch","runtime-epoch-private"},{"OperationNonce","nonce-private"},{"GuestToken","token-private"},
            {"Payload",{{"OnlineCapture",true},{"CutConfirmed",true},{"CheckpointId","checkpoint-1"},
                {"ExpectedConfigurationContent","{\"Name\":\"fixture\"}"},
                {"OriginalConfiguration",{{"Name","fixture"}}},{"NextConfiguration",{{"Name","fixture"}}},
                {"CreatedDisks",disks},
                {"Checkpoint",{{"Id","checkpoint-1"},{"Mode","Production"},{"Consistency","GuestQuiesced"},
                    {"Configuration",{{"Name","fixture"}}},{"Disks",disks}}}}}};
    }
    Json Diagnostic(Json const& operation)
    {return NanaBox::BuildNativeCheckpointPendingRecovery(operation);}
    void TestUnknownPivotFailsClosedAndDoesNotPromiseAutomaticRecovery()
    {
        auto operation=ValidOperation();operation["Payload"]["CutConfirmed"]=false;
        operation["Payload"]["CreatedDisks"][0]["PivotState"]="Attempted";
        auto value=Diagnostic(operation);
        Check(value.at("Status")=="InvalidJournal","Attempted pivot is rejected as an invalid online recovery journal");
        Check(value.at("RequiresAuthoritativeEvidence")==true,"unknown pivot requires authoritative attachment evidence");
        Check(value.at("CanAttemptStoppedRecovery")==false,"unknown pivot cannot be presented as safely recoverable");
        Check(value.at("AutomaticReconcileImplemented")==false,"unknown pivot does not promise automatic reconciliation");
        Check(value.at("CurrentAttachmentsVerified")==false,"journal diagnostic does not claim current attachments were verified");
        auto unknown=operation;unknown["Payload"]["CreatedDisks"][0]["PivotState"]="FutureState";
        auto unknownValue=Diagnostic(unknown);
        Check(unknownValue.at("Disks")[0][2]=="Unknown"&&unknownValue.at("CanAttemptStoppedRecovery")==false,
            "unrecognized pivot states are rendered Unknown and remain blocked");
        unknown["Payload"]["CutConfirmed"]=true;
        auto unknownAfterClaim=Diagnostic(unknown);
        Check(unknownAfterClaim.at("RequiresAuthoritativeEvidence")==true&&
            unknownAfterClaim.at("CanAttemptStoppedRecovery")==false,
            "CutConfirmed cannot override an unknown per-disk pivot result");
        auto serialized=value.dump();
        for(auto secret:{"C:\\private\\parent.vhdx","C:\\private\\child.vhdx","token-private","nonce-private","runtime-epoch-private","guest-secret"})
            Check(serialized.find(secret)==std::string::npos,"diagnostic projection excludes private paths and guest lease secrets");
    }
    void TestPartialCutCannotBeRecovered()
    {
        auto operation=ValidOperation();auto second=Disk("Prepared","2");second["ControllerId"]="SCSI-1";second["Location"]=1;
        operation["Payload"]["CreatedDisks"].push_back(second);
        operation["Payload"]["Checkpoint"]["Disks"].push_back(second);
        operation["Payload"]["CutConfirmed"]=false;
        auto value=Diagnostic(operation);
        Check(value.at("Status")=="InvalidJournal","partial multi-disk cut is rejected as an invalid online recovery journal");
        Check(value.at("RequiresAuthoritativeEvidence")==true&&value.at("CanAttemptStoppedRecovery")==false,
            "partially confirmed disks do not become an automatic recovery promise");
        Check(value.at("DiskCount")==2&&value.at("Disks").size()==2,"per-disk diagnostics retain both pivot states");
        operation["Payload"]["CutConfirmed"]=true;
        auto falseCutClaim=Diagnostic(operation);
        Check(falseCutClaim.at("RequiresAuthoritativeEvidence")==true&&
            falseCutClaim.at("CanAttemptStoppedRecovery")==false,
            "CutConfirmed cannot override a disk that is still only Prepared");
    }
    void TestConfirmedCutAndListingProjection()
    {
        auto operation=ValidOperation();auto value=Diagnostic(operation);
        Check(value.at("Status")=="ConfirmedCutAwaitingPublication","complete confirmed cut has a distinct recovery status");
        Check(value.at("JournalStructureReady")==true&&value.at("CanAttemptStoppedRecovery")==true,
            "complete confirmed journal allows the coordinator to attempt stopped recovery");
        Check(value.at("RequiresStoppedRecovery")==true&&value.at("RequiresAuthoritativeEvidence")==false,
            "confirmed cut is only a stopped coordinator recovery, not live attachment verification");
        Check(value.at("AutomaticReconcileImplemented")==false,"confirmed cut still does not claim automatic reconcile");

        Json catalog={{"Revision",7},{"CurrentParentId",""},{"Policy",Json::object()},
            {"PendingOperation",operation},{"Checkpoints",Json::array()}};
        auto page=NanaBox::BuildNativeCheckpointManagementPage(catalog,0);
        auto projected=page.at("Catalog").at("PendingOperation").at("Recovery");
        Check(projected==value,"listing exposes exactly the production recovery helper projection");
        Check(page.dump().size()<48*1024,"projected recovery and listing remain within the control transport budget");
    }
    void TestOnlineThawPhaseDoesNotProveCatalogPublication()
    {
        using Advice=NanaBox::CheckpointOnlineThawAdvice;
        auto advice=[](Json const& projection){return NanaBox::DescribeCheckpointOnlineThawAdvice(projection);};
        auto operation=ValidOperation();
        operation["Phase"]=NanaBox::NativeOnlineThawPendingPhase;
        operation["Payload"]["OnlineThawRetryAvailable"]=true;
        auto const& record=operation.at("Payload").at("Checkpoint");
        Json catalog={{"Revision",7},{"LastOperationId","older-operation"},
            {"CurrentParentId",""},{"Checkpoints",Json::array()},{"ActiveDisks",Json::array()}};
        auto before=NanaBox::BuildNativeCheckpointPendingRecovery(operation,&catalog);
        Check(before.at("CatalogCutEvidence")=="AtBaseRevision"&&before.at("OnlineThawFence")==true&&
            before.at("GuestThawReceiptRecorded")==false,"thaw phase can precede catalog publication");
        Check(before.at("CanRetryOnlineThaw")==false&&before.at("CanAttemptStoppedRecovery")==true,
            "base catalog forbids live retry and allows only stopped validation");
        Check(advice(before)==Advice::StoppedValidatePublication,"base revision advice requires stopped validation only");
        catalog["Revision"]=8;catalog["LastOperationId"]=operation.at("Id");
        catalog["CurrentParentId"]=record.at("Id");catalog["Checkpoints"].push_back(record);
        catalog["ActiveDisks"]=record.at("Disks");
        auto after=NanaBox::BuildNativeCheckpointPendingRecovery(operation,&catalog);
        Check(after.at("CatalogCutEvidence")=="PublishedEntry"&&after.at("GuestThawReceiptRecorded")==false&&
            after.at("CurrentAttachmentsVerified")==false,"published catalog does not prove guest thaw or live attachments");
        Check(after.at("CanRetryOnlineThaw")==true&&after.at("CanAttemptStoppedRecovery")==true,
            "published catalog plus owner evidence permits the qualified retry");
        Check(advice(after)==Advice::LiveRetryThaw,"exact published pending receipt can suggest qualified live retry");
        auto noOwner=operation;
        noOwner["Payload"]["OnlineThawRetryAvailable"]=false;
        Check(NanaBox::BuildNativeCheckpointPendingRecovery(noOwner,&catalog).at("CanRetryOnlineThaw")==false,
            "published catalog without owner evidence does not offer retry");
        Check(advice(NanaBox::BuildNativeCheckpointPendingRecovery(noOwner,&catalog))==Advice::StoppedValidateCut,
            "lack of an offered retry only suggests validation after exit, not an owner-availability assertion");
        auto foreign=catalog;
        foreign["Checkpoints"][0]["Name"]="replaced";
        auto conflicting=NanaBox::BuildNativeCheckpointPendingRecovery(operation,&foreign);
        Check(conflicting.at("CatalogCutEvidence")=="Conflict"&&conflicting.at("CanRetryOnlineThaw")==false&&
            conflicting.at("CanAttemptStoppedRecovery")==false,"known catalog conflict offers neither recovery action");
        Check(advice(conflicting)==Advice::PreserveConflict,"known conflict gives preservation advice instead of stopped recovery");
        operation["Phase"]=NanaBox::NativeOnlineThawRecordedPhase;
        operation["Payload"]["GuestThawConfirmed"]=true;
        auto recorded=NanaBox::BuildNativeCheckpointPendingRecovery(operation,&catalog);
        Check(recorded.at("CatalogCutEvidence")=="PublishedEntry"&&recorded.at("GuestThawReceiptRecorded")==true&&
            recorded.at("OnlineThawFence")==true,"receipt and cleanup are separate");
        Check(advice(recorded)==Advice::LiveFinishRecordedReceipt,"recorded receipt can finish journal, not replay thaw");
        auto withoutRetry=recorded;withoutRetry["CanRetryOnlineThaw"]=false;
        Check(advice(withoutRetry)==Advice::StoppedValidateRecordedReceipt,"stopped recorded receipt still needs validation");
        auto unknown=Diagnostic(operation);
        Check(unknown.at("CatalogCutEvidence")=="NotReported"&&unknown.at("CanRetryOnlineThaw")==false&&
            unknown.at("CanAttemptStoppedRecovery")==true,"unknown evidence permits only stopped validation");
        Check(advice(unknown)==Advice::RefreshCatalog,"missing catalog evidence is not proof of an unavailable owner");
        unknown["CatalogCutEvidence"]=false;
        Check(advice(unknown)==Advice::PreserveUnverified,"malformed evidence never offers a recovery path");
        Check(NanaBox::OnlineThawCatalogEvidenceText(unknown).empty(),
            "malformed evidence cannot throw or masquerade as a publication in the UI");
        unknown.erase("CatalogCutEvidence");
        Check(NanaBox::OnlineThawCatalogEvidenceText(unknown)=="NotReported","missing evidence remains distinct from malformed");
        auto malformedFlags=recorded;
        malformedFlags["CanRetryOnlineThaw"]="true";malformedFlags["CanAttemptStoppedRecovery"]=1;
        Check(!NanaBox::CheckpointRecoveryReportedFlag(malformedFlags,"CanAttemptStoppedRecovery")&&
            advice(malformedFlags)==Advice::PreserveUnverified,"malformed flags cannot enable any diagnostic advice");
        Check(advice(Json())==Advice::PreserveUnverified,"no thaw fence gives no thaw advice");
    }
    void TestMissingCutFieldsFailClosed()
    {
        for(auto key:{"NextConfiguration","OriginalConfiguration","ExpectedConfigurationContent","Checkpoint"})
        {
            auto operation=ValidOperation();operation["Payload"].erase(key);auto value=Diagnostic(operation);
            Check(value.at("CanAttemptStoppedRecovery")==false,"confirmed cut with a missing top-level journal field is blocked");
            Check(value.at("AutomaticReconcileImplemented")==false,"missing journal fields never claim automatic reconciliation");
        }
        auto missingRecordConfiguration=ValidOperation();missingRecordConfiguration["Payload"]["Checkpoint"].erase("Configuration");
        auto missingRecordDisks=ValidOperation();missingRecordDisks["Payload"]["Checkpoint"].erase("Disks");
        auto mismatchedDisks=ValidOperation();mismatchedDisks["Payload"]["Checkpoint"]["Disks"][0]["Location"]=7;
        auto mismatchedId=ValidOperation();mismatchedId["Payload"]["Checkpoint"]["Id"]="different";
        for(auto const* operation:{&missingRecordConfiguration,&missingRecordDisks,&mismatchedDisks,&mismatchedId})
        {
            auto value=Diagnostic(*operation);
            Check(value.at("CanAttemptStoppedRecovery")==false&&value.at("RequiresAuthoritativeEvidence")==true,
                "inconsistent checkpoint record fields block confirmed-cut recovery");
        }
    }
    void TestSafePreparedRetirementAndBounds()
    {
        auto operation=ValidOperation();auto prepared=Disk("Prepared");prepared.erase("ChildInfo");
        operation["Payload"]["CutConfirmed"]=false;operation["Payload"].erase("NextConfiguration");
        operation["Payload"].erase("Checkpoint");
        operation["Payload"]["CreatedDisks"]=Json::array({prepared});
        auto value=Diagnostic(operation);
        Check(value.at("Status")=="NoPivotRecorded"&&value.at("CanAttemptStoppedRecovery")==true,
            "preparation-only failure is distinguished as safe to retire through stopped recovery");
        Check(value.at("AutomaticReconcileImplemented")==false,"preparation retirement still is not automatic");

        auto oversized=ValidOperation();oversized["Payload"]["CreatedDisks"]=Json::array();
        oversized["Payload"]["Checkpoint"]["Disks"]=Json::array();
        for(unsigned i=0;i<257;++i){auto item=Disk();item["Location"]=i%64;item["ControllerId"]="SCSI-"+std::to_string(i/64);oversized["Payload"]["CreatedDisks"].push_back(item);}
        auto bounded=Diagnostic(oversized);
        Check(bounded.at("Status")=="InvalidJournal"&&bounded.at("CanAttemptStoppedRecovery")==false&&
            bounded.at("DiskDiagnosticsComplete")==false,"more than 256 disks produces bounded incomplete diagnostics and no recovery promise");

        auto tooManyControllers=ValidOperation();Json rows=Json::array();
        for(unsigned i=0;i<5;++i)
        {
            auto item=Disk("Prepared",std::to_string(i));item["ControllerId"]="SCSI-"+std::to_string(i);
            auto digits=std::string(32,'0');digits.back()=static_cast<char>('0'+i);
            item["ParentInfo"]["BackingIdentity"]="1234:"+digits;digits.front()='b';
            item["ChildInfo"]["BackingIdentity"]="1234:"+digits;rows.push_back(std::move(item));
        }
        tooManyControllers["Payload"]["CutConfirmed"]=false;tooManyControllers["Payload"].erase("NextConfiguration");
        tooManyControllers["Payload"]["CreatedDisks"]=rows;auto boundedControllers=Diagnostic(tooManyControllers);
        Check(boundedControllers.at("Controllers").size()==4&&boundedControllers.at("Disks")[4][0]==4,
            "controller overflow is represented by a bounded unknown controller index");
        Check(boundedControllers.at("DiskDiagnosticsComplete")==false&&boundedControllers.at("CanAttemptStoppedRecovery")==false,
            "too many distinct controllers are marked incomplete and cannot imply recovery safety");
    }
    Json CheckpointEntry(unsigned index,bool withWitness)
    {
        char id[37]{};std::snprintf(id,sizeof(id),"00000000-0000-4000-8000-%012u",index+1);
        Json entry={{"Id",id},{"ParentId",""},{"Name","checkpoint"},{"CreatedUtc","2026-01-01T00:00:00Z"},
            {"Mode","Production"},{"PrivateConfiguration","do-not-project"}};
        if(withWitness)entry["StateCapture"]={{"Version",1},{"GuestState","Transient"},
            {"RuntimeState","Transient"},{"MemoryState","Absent"}};
        return entry;
    }
    Json StateCatalog(unsigned count,bool supported,bool witness=true)
    {
        Json entries=Json::array();for(unsigned i=0;i<count;++i)entries.push_back(CheckpointEntry(i,witness));
        return {{"Revision",12},{"CurrentParentId",""},{"Policy",Json::object()},
            {"PendingOperation",nullptr},{"OnlineProductionStateSupported",supported},{"Checkpoints",std::move(entries)}};
    }
    Json StatePage(Json const& catalog,std::uint32_t offset,std::uint32_t size,bool complete)
    {
        Json entries=Json::array();auto end=(std::min)(static_cast<std::size_t>(offset+size),catalog.at("Checkpoints").size());
        for(std::size_t i=offset;i<end;++i)entries.push_back(catalog.at("Checkpoints").at(i));
        return {{"Success",true},{"Version",1},{"ListingVersion",1},{"Offset",offset},{"NextOffset",end},
            {"Total",catalog.at("Checkpoints").size()},{"Complete",complete},
            {"Catalog",{{"Revision",catalog.at("Revision")},{"CurrentParentId",""},{"Policy",Json::object()},
                {"PendingOperation",nullptr},{"OnlineProductionStateSupported",catalog.at("OnlineProductionStateSupported")},
                {"Checkpoints",std::move(entries)}}}};
    }
    void TestStateCaptureAndCapabilityListing()
    {
        auto catalog=StateCatalog(1,false);
        auto page=NanaBox::BuildNativeCheckpointManagementPage(catalog,0);
        auto projected=page.at("Catalog").at("Checkpoints").at(0);
        Check(page.at("Catalog").at("OnlineProductionStateSupported")==false,
            "runtime production-state capability is preserved in the listing projection");
        Check(projected.at("StateCaptureStatus")=="Recorded"&&!projected.contains("StateCapture"),
            "checkpoint witness presence is projected as status without returning its payload");
        catalog["Checkpoints"][0]["StateCapture"]["PrivateWitnessDetail"]="witness-secret";
        auto malformed=NanaBox::BuildNativeCheckpointManagementPage(catalog,0);
        Check(malformed.at("Catalog").at("Checkpoints").at(0).at("StateCaptureStatus")=="Malformed"&&
            malformed.dump().find("witness-secret")==std::string::npos,"malformed witness is labeled without leaking its extra fields");
        Check(page.dump().find("do-not-project")==std::string::npos&&page.dump().find("witness-secret")==std::string::npos,
            "listing omits saved configuration and private witness details");

        auto legacy=StateCatalog(1,false,false);
        auto legacyPage=NanaBox::BuildNativeCheckpointManagementPage(legacy,0);
        Check(legacyPage.at("Catalog").at("Checkpoints")[0].at("StateCaptureStatus")=="Unknown",
            "legacy checkpoint with no witness is marked Unknown");

        auto invalidCapability=StateCatalog(1,false);invalidCapability["OnlineProductionStateSupported"]="false";
        auto invalidPage=NanaBox::BuildNativeCheckpointManagementPage(invalidCapability,0);
        Check(!invalidPage.at("Catalog").contains("OnlineProductionStateSupported"),
            "non-Boolean runtime capability is omitted instead of mis-typed in the listing");

        auto first=StateCatalog(33,false),changed=StateCatalog(33,true);unsigned calls=0;
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages([&](Json const& request)
            {
                auto offset=request.at("Offset").get<std::uint32_t>();++calls;
                return offset==0?StatePage(first,0,32,false):StatePage(changed,32,1,true);
            },[]()->std::uint32_t{return 1000;});
        })&&calls==2,"capability changing between listing pages rejects the mixed result");

        auto stable=NanaBox::ReadAllNativeCheckpointManagementPages([&](Json const& request)
        {
            auto offset=request.at("Offset").get<std::uint32_t>();
            return StatePage(first,offset,32,offset+32>=33);
        },[]()->std::uint32_t{return 1000;});
        Check(stable.at("OnlineProductionStateSupported")==false&&stable.at("Checkpoints").size()==33,
            "stable capability is retained across a complete multi-page listing");
    }
    void TestRecoveryResultArtifactMaintenance()
    {
        for(auto const& outcome:{Json{{"Started",false}},Json{{"GuestThawConfirmed",true}}})
        {
            auto response=outcome;response["Success"]=true;
            response["Catalog"]={{"Revision",13},{"PrivatePath","never serialized"}};
            auto clean=NanaBox::SummarizeNativeCheckpointRecoveryResult(response);
            auto expected=outcome;expected["Success"]=true;expected["Version"]=1;expected["CatalogRevision"]=13;
            Check(clean==expected,"clean recovery reports success without serializing the catalog");
            response["Catalog"]["ArtifactMaintenancePending"]=false;
            Check(NanaBox::SummarizeNativeCheckpointRecoveryResult(response)==expected,
                "an explicit false does not produce a maintenance warning");
            response["Catalog"]["ArtifactMaintenancePending"]="true";
            Check(NanaBox::SummarizeNativeCheckpointRecoveryResult(response)==expected,
                "untyped catalog data does not become a maintenance result");
            response["Catalog"]["ArtifactMaintenancePending"]=true;
            expected["ArtifactMaintenancePending"]=true;
            Check(NanaBox::SummarizeNativeCheckpointRecoveryResult(response)==expected,
                "retained storage maintenance is reported without changing recovery or thaw success");
        }
    }
    void TestExplicitArtifactSelection()
    {
        std::string const first="00000000-0000-4000-8000-000000000001";
        std::string const second="00000000-0000-4000-8000-000000000002";
        Json analysis={{"Version",1},{"LedgerRevision",19},{"CensusComplete",true},
            {"Candidates",Json::array({Json{{"Id",first},{"PrivatePath","never on wire"}},Json{{"Id",second}}})}};
        auto build=[&](std::vector<std::string> const& ids)
        {return NanaBox::BuildReviewedCheckpointArtifactReclaimRequest(analysis,ids);};
        auto request=build({second});
        Check(request==Json{{"Version",1},{"Action","ReclaimArtifacts"},{"ExpectedLedgerRevision",19},
            {"ArtifactIds",Json::array({second})}},"manual reclaim sends only the selected ID and exact census revision");
        Check(Rejects([&]{(void)build({});}),"the default no-selection state cannot reclaim");
        Check(Rejects([&]{(void)build({second,second});}),"duplicate manual selection is rejected");
        Check(Rejects([&]{(void)build({"00000000-0000-4000-8000-000000000003"});}),"non-offered ID cannot be reclaimed");
        analysis["CensusComplete"]=false;
        Check(Rejects([&]{(void)build({second});}),"incomplete census never authorizes a request");
        analysis["CensusComplete"]=true;
        analysis["Candidates"].erase(1);
        analysis["LedgerRevision"]=20;
        Check(Rejects([&]{(void)build({second});}),"a selection removed by refresh cannot be submitted");
        Check(build({first}).at("ExpectedLedgerRevision")==20,"fresh selections use the refreshed exact ledger revision");
        analysis["Candidates"].push_back(analysis["Candidates"].at(0));
        Check(Rejects([&]{(void)build({first});}),"duplicate census IDs fail closed");
    }
    void TestRestorePreflight()
    {
        struct Configuration { std::string GuestStateFile,RuntimeStateFile,SaveStateFile; };
        Configuration saved{"","","private-memory-path"}, destination{"private-guest-path","private-runtime-path",""};
        std::string const id="00000000-0000-4000-8000-000000000001";
        Json request={{"Version",1},{"Action","RestorePreflight"},{"Id",id},{"ExpectedRevision",18}};
        auto parsed=NanaBox::ParseNativeCheckpointRequest(request);
        Check(parsed.Action==NanaBox::NativeCheckpointAction::InspectRestorePreflight&&parsed.Id==id&&parsed.ExpectedRevision==18,
            "restore preflight is tied to one exact checkpoint and revision");
        auto invalid=request;invalid.erase("ExpectedRevision");
        Check(Rejects([&]{(void)NanaBox::ParseNativeCheckpointRequest(invalid);}),"restore preflight rejects missing revision");
        invalid=request;invalid["Configuration"]="not accepted from caller";
        Check(Rejects([&]{(void)NanaBox::ParseNativeCheckpointRequest(invalid);}),"restore preflight accepts no supplied configuration");

        auto inspect=[&](Json const& record,bool sameVm=true,bool runtime=false,bool pending=false)
        {return NanaBox::BuildNativeCheckpointRestorePreflight(id,18,record,saved,destination,sameVm,runtime,pending);};
        Json witnessed={{"StateCapture",NanaBox::NativeCheckpointStateCaptureWitness(saved)}};
        auto report=inspect(witnessed);
        auto evidence=report.at("RestorePreflight");
        Check(report.at("ReadOnly")==true&&report.at("CatalogRevision")==18&&report.dump().find("private-")==std::string::npos,
            "preflight is read-only and does not expose checkpoint or destination paths");
        Check(evidence.at("SavedState").at("MemoryState")=="Captured"&&
            evidence.at("DestinationConfigurationState").at("GuestState")=="Configured"&&
            evidence.at("DestinationConfigurationState").at("MemoryState")=="Absent"&&
            evidence.at("SavedStateWitness")=="MatchesSavedConfiguration"&&evidence.at("KnownBlockers").empty(),
            "valid witness distinguishes retained saved memory from destination declarations");
        Check(evidence.at("HostCompatibilityTested")==false&&evidence.at("FileIdentitiesVerified")==false&&
            evidence.at("StoppedOwnershipVerified")==false&&!evidence.contains("CanRestore"),
            "configuration preview does not certify restore eligibility");
        evidence=inspect(Json::object(),false,true,true).at("RestorePreflight");
        Check(evidence.at("SavedStateWitness")=="LegacyUnrecorded"&&evidence.at("KnownBlockers")==
            Json::array({"VmIdentityMismatch","LocalRuntimeOrTransitionHeld","PendingCheckpointRecovery","LegacyGuestStateOmitted","LegacyRuntimeStateOmitted"}),
            "foreign identity, local owner, journal and legacy omissions remain independent blockers");
        witnessed["StateCapture"]["MemoryState"]="Absent";
        evidence=inspect(witnessed).at("RestorePreflight");
        Check(evidence.at("SavedStateWitness")=="Mismatch"&&evidence.at("KnownBlockers")==Json::array({"SavedStateWitnessMismatch"}),
            "an inconsistent witness is reported, never treated as a legacy checkpoint");
    }
    void TestStoppedDeletionListing()
    {
        Json config={{"Secret","private configuration bytes"}};
        auto bytes=config.dump();
        Json expected={{"Revision",8},{"LastOperationId","previous"},{"CurrentParentId",""},{"Checkpoints",Json::array()}};
        Json catalog=expected;catalog["Revision"]=9;catalog["LastOperationId"]="deletion";
        catalog["PendingOperation"]={{"Id","deletion"},{"Kind","RemoveGraph"},{"Phase","ConfigurationPublished"},{"BaseRevision",8},
            {"Payload",{{"NextConfiguration",config},{"NextCatalog",expected},{"ExpectedConfigurationContent","previous private bytes"}}}};
        auto page=NanaBox::BuildNativeCheckpointManagementPage(catalog,0,9,&bytes);
        auto evidence=page.at("Catalog").at("PendingOperation").at("Recovery");
        Check(evidence.at("Status")=="ExactDeletionPublication"&&page.dump().find("private")==std::string::npos,
            "listing contains exact readback summary, not protected contents");
        catalog["PendingOperation"]["Kind"]="Delete";
        page=NanaBox::BuildNativeCheckpointManagementPage(catalog,0,9);
        Check(page.at("Catalog").at("PendingOperation").at("Recovery").at("CanAttemptStoppedRecovery")==false,
            "legacy ambiguous delete is held even when configuration readback is not supplied");
    }
    Json LostHostThawReceipt()
    {
        return {{"Id","00000000-0000-4000-8000-000000000001"},{"Kind","Create"},
            {"Phase",NanaBox::NativeProductionThawReceiptPhase},{"BaseRevision",12},
            {"Payload",{{"ContinuationCapture",true},{"SourceRuntimeEpoch","source-epoch"},
                {"CreatedDisks",Json::array()}, {"PausedCutConfirmed",true},
                {"ContinuationSaved",true},{"GuestThawConfirmed",true},
                {"ThawRuntimeEpoch","continuation-epoch"},
                {"ThawConfigurationContent","thawed-config"},
                {"AuthorizedContinuationContent","saved-continuation-config"}}}};
    }
    void TestLostHostProductionThawReceipt()
    {
        auto valid=LostHostThawReceipt();
        Json catalog={{"Revision",13},{"LastOperationId",valid.at("Id")}};
        auto report=NanaBox::InspectLostHostProductionSave(valid,"source-epoch",13,&catalog);
        auto view=NanaBox::BuildNativeCheckpointPendingRecovery(valid,&catalog);
        Check(view.at("CatalogPublicationEvidence")=="MatchingPublication"&&
            view.at("StoppedJournalReconcileAvailable")==true,"listing shares the exact continuation evidence classifier");
        auto foreign=catalog;foreign["LastOperationId"]="different";
        auto conflict=NanaBox::BuildNativeCheckpointPendingRecovery(valid,&foreign);
        Check(conflict.at("GuestThawReceiptRecorded")==true&&conflict.at("StoppedJournalReconcileAvailable")==false&&
            conflict.at("Status")=="ContinuationCatalogNotVerified","a stray thaw receipt does not suggest stopped reconciliation");
        Check(report.at("NativeSaveOutcome")=="Succeeded"&&report.at("Terminal")==true&&
            report.at("GuestThawConfirmed")==true&&report.at("StoppedJournalReconcileAvailable")==true,
            "complete committed thaw receipt enables stopped journal reconciliation");
        Check(report.at("AutomaticReconcileImplemented")==false&&report.at("CleanupAuthorized")==false&&
            report.at("RetainRamAndAllDiskReferences")==true,
            "receipt authorizes metadata reconciliation only and retains RAM and disk references");

        auto old=valid;old["Phase"]="ContinuationAwaitingThaw";old["Payload"].erase("ThawRuntimeEpoch");
        auto oldReport=NanaBox::InspectLostHostProductionSave(old,"source-epoch",13);
        Check(oldReport.at("NativeSaveOutcome")=="Unknown"&&oldReport.at("Terminal")==false&&
            oldReport.at("StoppedJournalReconcileAvailable")==false&&oldReport.at("GuestThawConfirmed")==false,
            "legacy awaiting-thaw journal remains unknown and cannot reconcile in a new process");

        Check(Rejects([&]{(void)NanaBox::InspectLostHostProductionSave(valid,"different-source-epoch",13);}),
            "receipt cannot be inspected under a different source runtime epoch");

        for(auto const& [key,value]:std::vector<std::pair<std::string,Json>>{
            {"PausedCutConfirmed",false},{"ContinuationSaved",false},{"GuestThawConfirmed",false},
            {"ThawRuntimeEpoch",""},{"ThawConfigurationContent",""}})
        {
            auto incomplete=valid;incomplete["Payload"][key]=value;
            auto result=NanaBox::InspectLostHostProductionSave(incomplete,"source-epoch",13);
            Check(result.at("NativeSaveOutcome")=="Unknown"&&result.at("StoppedJournalReconcileAvailable")==false,
                "receipt missing a required cut, save, thaw or continuation identity remains unknown");
        }

        auto missingAuthorized=valid;missingAuthorized["Payload"].erase("AuthorizedContinuationContent");
        Check(Rejects([&]{(void)NanaBox::InspectLostHostProductionSave(missingAuthorized,"source-epoch",13);}),
            "receipt missing authorized continuation content fails closed");
        auto emptyAuthorized=valid;emptyAuthorized["Payload"]["AuthorizedContinuationContent"]="";
        auto emptyReport=NanaBox::InspectLostHostProductionSave(emptyAuthorized,"source-epoch",13);
        Check(emptyReport.at("NativeSaveOutcome")=="Unknown"&&emptyReport.at("StoppedJournalReconcileAvailable")==false,
            "empty authorized continuation content does not claim the native save succeeded");
    }
}

int main()
{
    try
    {
        Check(Diagnostic(nullptr).is_null(),"no pending operation has no recovery diagnostic");
        TestUnknownPivotFailsClosedAndDoesNotPromiseAutomaticRecovery();
        TestPartialCutCannotBeRecovered();
        TestConfirmedCutAndListingProjection();
        TestOnlineThawPhaseDoesNotProveCatalogPublication();
    TestMissingCutFieldsFailClosed();
        TestSafePreparedRetirementAndBounds();
        TestStateCaptureAndCapabilityListing();
        TestLostHostProductionThawReceipt();
        TestStoppedDeletionListing();
        TestRestorePreflight();
        TestExplicitArtifactSelection();
        TestRecoveryResultArtifactMaintenance();
    }
    catch(std::exception const& error){++Failures;std::cerr<<"UNEXPECTED: "<<error.what()<<'\n';}
    std::cout<<"Native checkpoint recovery view checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
