#include <winrt/base.h>
#include "CheckpointArtifactConfiguration.h"
#include "CheckpointArtifactCreationOwner.h"
#include <iostream>

using NanaBox::PlanCheckpointCreationOwnerTransfer;
namespace
{
    using Json=nlohmann::json;
    constexpr char Operation[]="aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
    constexpr char OtherOperation[]="bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
    constexpr char ArtifactId[]="cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    constexpr char UnreferencedArtifactId[]="dddddddd-dddd-4ddd-8ddd-dddddddddddd";
    constexpr char Source[]="C:\\fixture\\source.7b";
    constexpr char Target[]="C:\\fixture\\clone.7b";
    constexpr char ReferencedPath[]="C:\\fixture\\clone.vhdx";
    constexpr char UnreferencedPath[]="C:\\fixture\\partial.vhdx";
    constexpr char Identity[]="1:0123456789abcdef0123456789abcdef";
    constexpr char UnreferencedIdentity[]="1:fedcba9876543210fedcba9876543210";
    int Checks=0,Failures=0;

    void Check(bool value,char const* label)
    {
        ++Checks;
        if(!value){++Failures;std::cerr<<"FAIL: "<<label<<'\n';}
    }
    template<typename Action> bool Rejects(Action&& action)
    {try{action();return false;}catch(...){return true;}}

    Json Artifact(char const* id,char const* identity,char const* path,char const* owner=Source)
    {
        return {{"Id",id},{"BackingIdentity",identity},{"Path",path},{"CreationOperation",Operation},
            {"Origin","AcknowledgedCreation"},{"Exposure","ClosedManaged"},{"State","Live"},
            {"CreationFlushed",true},{"OwnerConfiguration",owner}};
    }
    Json Intent(char const* id,char const* artifactId,char const* path,char const* owner=Source)
    {
        return {{"Id",id},{"ArtifactId",artifactId},{"Target",path},{"Operation",Operation},
            {"State","Closed"},{"Configuration",owner}};
    }
    Json Ledger()
    {
        return {{"Artifacts",Json::array({Artifact(ArtifactId,Identity,ReferencedPath),
                Artifact(UnreferencedArtifactId,UnreferencedIdentity,UnreferencedPath)})},
            {"CreationIntents",Json::array({Intent(ArtifactId,ArtifactId,ReferencedPath),
                Intent(UnreferencedArtifactId,UnreferencedArtifactId,UnreferencedPath)})}};
    }
    std::map<std::string,std::string> ActualReferences()
    {
        NanaBox::VirtualMachineConfiguration configuration{};
        configuration.ScsiDevices.clear();
        NanaBox::ScsiDeviceConfiguration disk{};
        disk.Type=NanaBox::ScsiDeviceType::VirtualDisk;
        disk.Path=ReferencedPath;
        configuration.ScsiDevices.push_back(std::move(disk));
        auto references=NanaBox::CheckpointConfigurationReferences(configuration,L"C:\\fixture");
        Check(references.size()==1&&references[0].Kind==NanaBox::CheckpointArtifactKind::VirtualDisk,
            "actual clone configuration produces exactly one managed VHDX reference");
        if(references.size()!=1)return {};
        return {{Identity,winrt::to_string(references[0].Path)}};
    }

    void TestOnlyActualReferencesTransfer()
    {
        auto ledger=Ledger();
        auto next=PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());
        Check(next.at("Artifacts").at(0).at("OwnerConfiguration")==Target,
            "referenced output from this creation operation transfers to the new owner");
        Check(next.at("CreationIntents").at(0).at("Configuration")==Target,
            "matching creation receipt transfers with the artifact");
        Check(next.at("Artifacts").at(1).at("OwnerConfiguration")==Source&&
            next.at("CreationIntents").at(1).at("Configuration")==Source,
            "unreferenced partial output and receipt retain their original owner");
        Check(ledger.at("Artifacts").at(0).at("OwnerConfiguration")==Source,
            "planner leaves its input ledger immutable");

        auto repeated=PlanCheckpointCreationOwnerTransfer(next,Operation,Source,Target,ActualReferences());
        Check(repeated==next,"transfer is idempotent when owner is already the requested new owner");

        auto acknowledged=Ledger(); acknowledged["CreationIntents"][0]["State"]="Acknowledged";
        auto ackResult=PlanCheckpointCreationOwnerTransfer(acknowledged,Operation,Source,Target,ActualReferences());
        Check(ackResult.at("Artifacts").at(0).at("OwnerConfiguration")==Target,
            "acknowledged receipt is eligible as well as closed receipt");
    }

    void TestOperationOwnerAndIdentityRejection()
    {
        Check(Rejects([]{PlanCheckpointCreationOwnerTransfer(Ledger(),OtherOperation,Source,Target,ActualReferences());}),
            "wrong operation cannot claim a creation output");
        Check(Rejects([]{PlanCheckpointCreationOwnerTransfer(Ledger(),Operation,OtherOperation,Target,ActualReferences());}),
            "wrong expected owner cannot transfer an output");

        auto foreignOwner=Ledger(); foreignOwner["Artifacts"][0]["OwnerConfiguration"]=OtherOperation;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(foreignOwner,Operation,Source,Target,ActualReferences());}),
            "artifact already owned by an unrelated configuration is rejected");
        auto foreignIntent=Ledger(); foreignIntent["CreationIntents"][0]["Configuration"]=OtherOperation;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(foreignIntent,Operation,Source,Target,ActualReferences());}),
            "receipt owned by an unrelated configuration is rejected");

        auto wrongIdentity=std::map<std::string,std::string>{{OtherOperation,ReferencedPath}};
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(Ledger(),Operation,Source,Target,wrongIdentity);}),
            "reference identity must match the artifact backing identity");
        auto wrongPath=std::map<std::string,std::string>{{Identity,UnreferencedPath}};
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(Ledger(),Operation,Source,Target,wrongPath);}),
            "reference path must match the acknowledged output path");
        auto missingPath=std::map<std::string,std::string>{{Identity,"C:\\fixture\\missing.vhdx"}};
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(Ledger(),Operation,Source,Target,missingPath);}),
            "actual configuration reference to an unreceipted path is rejected");
    }

    void TestStateExposureAndReceiptRejection()
    {
        for(auto state:{"Pending","Deleted","Unknown"})
        {
            auto ledger=Ledger(); ledger["Artifacts"][0]["State"]=state;
            Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());}),
                "non-live or deleted artifact cannot transfer");
        }
        auto unflushed=Ledger(); unflushed["Artifacts"][0]["CreationFlushed"]=false;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(unflushed,Operation,Source,Target,ActualReferences());}),
            "unflushed creation output cannot transfer");

        for(auto origin:{"Imported","External","Unknown"})
        {
            auto ledger=Ledger(); ledger["Artifacts"][0]["Origin"]=origin;
            Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());}),
                "non-acknowledged native creation origin cannot transfer");
        }
        for(auto exposure:{"Open","Unknown","Unmanaged"})
        {
            auto ledger=Ledger(); ledger["Artifacts"][0]["Exposure"]=exposure;
            Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());}),
                "artifact exposure must be closed and managed");
        }
        auto incomplete=Ledger(); incomplete["CreationIntents"][0]["State"]="Creating";
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(incomplete,Operation,Source,Target,ActualReferences());}),
            "unacknowledged creation intent is rejected");
        auto intentOperation=Ledger(); intentOperation["CreationIntents"][0]["Operation"]=OtherOperation;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(intentOperation,Operation,Source,Target,ActualReferences());}),
            "receipt operation must match the artifact operation");
        auto intentTarget=Ledger(); intentTarget["CreationIntents"][0]["Target"]=UnreferencedPath;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(intentTarget,Operation,Source,Target,ActualReferences());}),
            "receipt target must match the actual referenced path");
        auto intentArtifact=Ledger(); intentArtifact["CreationIntents"][0]["ArtifactId"]=UnreferencedArtifactId;
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(intentArtifact,Operation,Source,Target,ActualReferences());}),
            "receipt artifact id must match the referenced creation record");
    }

    void TestDuplicateActiveRecordsReject()
    {
        auto ledger=Ledger();
        ledger["Artifacts"].push_back(Artifact(UnreferencedArtifactId,Identity,ReferencedPath));
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());}),
            "duplicate active records for one backing identity are rejected");

        auto duplicateReceipt=Ledger();
        duplicateReceipt["CreationIntents"].push_back(Intent(ArtifactId,ArtifactId,ReferencedPath));
        Check(Rejects([&]{PlanCheckpointCreationOwnerTransfer(duplicateReceipt,Operation,Source,Target,ActualReferences());}),
            "duplicate creation receipts for one artifact are rejected");
    }

    void TestCreationReferencesPinOnlyAcknowledgedEvidence()
    {
        auto ledger=Ledger();
        ledger["CreationIntents"][0]["State"]="Acknowledged";
        ledger["CreationIntents"][1]["State"]="AcknowledgedRetained";
        auto refs=NanaBox::CheckpointCreationIntentReferences(ledger);
        Check(refs==std::set<std::string>{Identity,UnreferencedIdentity},
            "pending acknowledged receipts pin their own exact backing identities");

        auto partial=Ledger();
        auto& intent=partial["CreationIntents"][0];
        intent["State"]="Creating";
        intent.erase("ArtifactId");
        intent["SourceReferences"]=Json::array({Identity,UnreferencedIdentity});
        auto partialRefs=NanaBox::CheckpointCreationIntentReferences(partial);
        Check(partialRefs==std::set<std::string>{Identity,UnreferencedIdentity},
            "incomplete creation intent retains only its source references");

        auto badState=Ledger();
        badState["CreationIntents"][0]["State"]="Acknowledged";
        badState["CreationIntents"][0].erase("ArtifactId");
        Check(Rejects([&]{NanaBox::CheckpointCreationIntentReferences(badState);}),
            "acknowledged receipt without backing identity fails closed");
        auto badArtifact=Ledger();
        badArtifact["CreationIntents"][0]["State"]="Acknowledged";
        badArtifact["Artifacts"][0]["CreationFlushed"]=false;
        Check(Rejects([&]{NanaBox::CheckpointCreationIntentReferences(badArtifact);}),
            "unflushed acknowledged receipt does not manufacture a retained identity");
    }

    Json CloneCompletionLedger()
    {
        auto ledger=Ledger();
        for(auto& intent:ledger["CreationIntents"])
        {
            intent["State"]="Acknowledged";
            intent["RetainUnpublishedOutput"]=true;
        }
        return ledger;
    }

    void TestCloneCompletionAndPartialRetention()
    {
        auto ledger=CloneCompletionLedger();
        auto before=NanaBox::CheckpointCreationIntentReferences(ledger);
        Check(before==std::set<std::string>{Identity,UnreferencedIdentity},
            "both acknowledged clone outputs remain protected before publication completion");

        auto transfer=PlanCheckpointCreationOwnerTransfer(ledger,Operation,Source,Target,ActualReferences());
        Check(transfer["CreationIntents"][0].at("ClonePublicationOwner")==Target,
            "selected referenced clone receipt records planner publication evidence");
        auto complete=NanaBox::PlanCheckpointCreationOperationCompletion(transfer,Operation);
        Check(complete["CreationIntents"][0].at("State")=="Closed"&&
            !complete["CreationIntents"][0].contains("RetentionReason"),
            "selected clone with matching publication proof closes normally");
        Check(complete["CreationIntents"][1].at("State")=="AcknowledgedRetained"&&
            complete["CreationIntents"][1].at("RetentionReason")=="UnpublishedCloneOutputRequiresExplicitRecovery",
            "unselected acknowledged output is explicitly retained");
        auto after=NanaBox::CheckpointCreationIntentReferences(complete);
        Check(after==std::set<std::string>{UnreferencedIdentity},
            "completion releases only the selected output and retains the unselected backing identity");

        auto wrongEvidence=transfer;
        wrongEvidence["Artifacts"][0]["OwnerConfiguration"]=Source;
        Check(Rejects([&]{NanaBox::PlanCheckpointCreationOperationCompletion(wrongEvidence,Operation);}),
            "publication evidence inconsistent with actual artifact ownership is rejected");
        auto wrongReceipt=transfer;
        wrongReceipt["CreationIntents"][0]["ClonePublicationOwner"]=Source;
        Check(Rejects([&]{NanaBox::PlanCheckpointCreationOperationCompletion(wrongReceipt,Operation);}),
            "publication evidence must bind to the final owner configuration");
    }

    void TestTraditionalCreationCompletionRemainsCompatible()
    {
        auto ledger=Ledger();
        ledger["CreationIntents"][0]["State"]="Creating";
        ledger["CreationIntents"][0].erase("ArtifactId");
        ledger["CreationIntents"][0]["SourceReferences"]=Json::array({Identity});
        ledger["CreationIntents"][1]["State"]="Acknowledged";
        auto completed=NanaBox::PlanCheckpointCreationOperationCompletion(ledger,Operation);
        Check(completed["CreationIntents"][0].at("State")=="UnknownPartialRetained",
            "traditional interrupted creation remains protected as an unknown partial");
        Check(completed["CreationIntents"][1].at("State")=="Closed"&&
            !completed["CreationIntents"][1].contains("RetentionReason"),
            "traditional acknowledged output still closes without clone-retention policy");
        Check(NanaBox::CheckpointCreationIntentReferences(completed)==std::set<std::string>{Identity},
            "traditional completion releases the acknowledged output but retains partial source references");
    }
}

int main()
{
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    TestOnlyActualReferencesTransfer();
    TestOperationOwnerAndIdentityRejection();
    TestStateExposureAndReceiptRejection();
    TestDuplicateActiveRecordsReject();
    TestCreationReferencesPinOnlyAcknowledgedEvidence();
    TestCloneCompletionAndPartialRetention();
    TestTraditionalCreationCompletionRemainsCompatible();
    std::cout<<Checks<<" creation owner transfer planner checks; "<<Failures<<" failed\n";
    return Failures==0?0:1;
}
