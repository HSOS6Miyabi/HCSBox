#include "NativeCheckpointListing.h"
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
        Check(value.at("Status")=="ManualEvidenceRequired","Attempted pivot is diagnosed as unknown/manual evidence required");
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
        Check(value.at("Status")=="ManualEvidenceRequired","partial multi-disk cut requires manual evidence");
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
}

int main()
{
    try
    {
        Check(Diagnostic(nullptr).is_null(),"no pending operation has no recovery diagnostic");
        TestUnknownPivotFailsClosedAndDoesNotPromiseAutomaticRecovery();
        TestPartialCutCannotBeRecovered();
        TestConfirmedCutAndListingProjection();
        TestMissingCutFieldsFailClosed();
        TestSafePreparedRetirementAndBounds();
    }
    catch(std::exception const& error){++Failures;std::cerr<<"UNEXPECTED: "<<error.what()<<'\n';}
    std::cout<<"Native checkpoint recovery view checks: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
