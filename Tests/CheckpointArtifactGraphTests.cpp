// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "CheckpointArtifactSelection.h"
#include "CheckpointArtifactRequest.h"
#include <iostream>

using namespace NanaBox;
namespace
{
    int checks=0,failures=0;
    void Check(bool value,char const* name){++checks;if(!value){++failures;std::cerr<<"FAIL: "<<name<<"\n";}}
    template<class F> bool Throws(F&& f){try{f();return false;}catch(std::exception const&){return true;}}
    std::string Id(unsigned n)
    {
        char b[37];std::snprintf(b,sizeof(b),"00000000-0000-0000-0000-%012u",n);return b;
    }
    std::string FileId(unsigned n)
    {
        char b[64];std::snprintf(b,sizeof(b),"%u:%032x",1u,n);return b;
    }
    CheckpointArtifact Eligible(unsigned n)
    {
        CheckpointArtifact a;a.Id=Id(n);a.Path="C:\\private-fixture\\artifact.vhdx";a.StorageRoot="C:\\private-fixture";
        a.BackingIdentity=FileId(n);a.OwnerConfiguration=Id(900);a.CreationOperation=Id(1000+n);a.RetirementOperation=Id(2000+n);
        a.Origin=CheckpointArtifactOrigin::AcknowledgedCreation;a.Exposure=CheckpointArtifactExposure::ClosedManaged;
        a.State=CheckpointArtifactState::Retired;a.CreationFlushed=true;a.CreationTime=1;a.RetiredWriteTime=2;a.RetiredChangeTime=3;a.RetiredLength=4096;a.AllocatedBytes=4096;return a;
    }
    CheckpointArtifactCensus Complete(std::uint64_t revision=7)
    {CheckpointArtifactCensus c;c.LedgerRevision=revision;c.Complete=true;return c;}
    CheckpointArtifactDecision PlanOne(CheckpointArtifact a,CheckpointArtifactCensus c=Complete(),std::uint64_t revision=7)
    {auto r=PlanCheckpointArtifactReclamation({a},revision,c);return r.at(0);}
}
int main()
{
    auto clean=Eligible(1);auto decision=PlanOne(clean);
    Check(decision.Reclaimable&&decision.Reason=="ProvenUnreferencedOwnedArtifact","fully acknowledged closed retired artifact can be reclaimed");
    Check(decision.AllocatedBytes==4096,"planner reports allocated bytes");

    auto active=clean;active.State=CheckpointArtifactState::Live;
    Check(!PlanOne(active).Reclaimable,"live artifact protects itself");
    auto pending=clean;pending.State=CheckpointArtifactState::PendingDelete;
    Check(PlanOne(pending).Reason=="RecoverProtectedDeletionJournal","pending deletion journal protects artifact");
    auto unflushed=clean;unflushed.CreationFlushed=false;
    Check(!PlanOne(unflushed).Reclaimable,"unflushed creation is retained");
    auto imported=clean;imported.Origin=CheckpointArtifactOrigin::Imported;
    Check(!PlanOne(imported).Reclaimable,"imported artifact is retained");
    auto unknown=clean;unknown.Origin=CheckpointArtifactOrigin::Unknown;
    Check(!PlanOne(unknown).Reclaimable,"unknown provenance is retained");
    auto external=clean;external.Exposure=CheckpointArtifactExposure::KnownExternal;
    Check(!PlanOne(external).Reclaimable,"known external exposure is retained");
    auto exposureUnknown=clean;exposureUnknown.Exposure=CheckpointArtifactExposure::Unknown;
    Check(!PlanOne(exposureUnknown).Reclaimable,"unknown exposure is retained");

    auto activeRef=Complete();activeRef.DirectReferences.emplace(clean.BackingIdentity);
    Check(PlanOne(clean,activeRef).Reason=="ReferencedByActiveSnapshotRamJournalOrExternalChain","active restore point reference retains artifact");
    auto ram=Complete();ram.DirectReferences.emplace(clean.BackingIdentity);
    Check(!PlanOne(clean,ram).Reclaimable,"RAM state reference retains artifact");
    auto externalChain=Complete();externalChain.DirectReferences.emplace(FileId(80));externalChain.Dependencies[FileId(80)].emplace(clean.BackingIdentity);
    Check(!PlanOne(clean,externalChain).Reclaimable,"external chain dependency retains artifact");

    auto child=Complete();child.DirectReferences.emplace(FileId(10));child.Dependencies[FileId(10)].emplace(clean.BackingIdentity);
    Check(!PlanOne(clean,child).Reclaimable,"retained child protects parent through dependency closure");
    auto grandchild=Complete();grandchild.DirectReferences.emplace(FileId(11));grandchild.Dependencies[FileId(11)].emplace(FileId(10));grandchild.Dependencies[FileId(10)].emplace(clean.BackingIdentity);
    Check(!PlanOne(clean,grandchild).Reclaimable,"multi-level retained child protects ancestor");
    auto unknownChild=Eligible(2);unknownChild.Origin=CheckpointArtifactOrigin::Unknown;
    auto two=Complete();two.Dependencies[unknownChild.BackingIdentity].emplace(clean.BackingIdentity);
    auto twoPlans=PlanCheckpointArtifactReclamation({clean,unknownChild},7,two);
    Check(!twoPlans[0].Reclaimable&&!twoPlans[1].Reclaimable,"unknown child and its ancestor are retained");

    auto stale=Complete(6);
    Check(PlanOne(clean,stale,7).Reason=="IncompleteOrStaleGlobalCensus","stale ledger revision fails closed");
    auto incomplete=Complete();incomplete.Complete=false;
    Check(!PlanOne(clean,incomplete).Reclaimable,"incomplete global census fails closed");
    auto reason=Complete();reason.IncompleteReasons.emplace_back("unreadable catalog");
    Check(!PlanOne(clean,reason).Reclaimable,"census diagnostics fail closed");

    auto duplicate=clean;duplicate.Id=Id(2);duplicate.BackingIdentity=clean.BackingIdentity;
    auto duplicatePlans=PlanCheckpointArtifactReclamation({clean,duplicate},7,Complete());
    Check(!duplicatePlans[0].Reclaimable&&!duplicatePlans[1].Reclaimable,"duplicate physical file identity retains both owners");
    auto sameVhdGuid=clean;auto samePhysical=Eligible(2);samePhysical.Id=Id(2);
    samePhysical.BackingIdentity=clean.BackingIdentity;
    Check(!PlanCheckpointArtifactReclamation({clean,samePhysical},7,Complete())[0].Reclaimable,
        "reused virtual disk GUID does not override duplicate physical identity");

    auto badIdentity=clean;badIdentity.BackingIdentity="not-a-file-id";
    Check(Throws([&]{(void)PlanOne(badIdentity);}),"invalid physical identity rejected");
    auto badPath=clean;badPath.Path.clear();
    Check(Throws([&]{(void)PlanOne(badPath);}),"empty source path rejected");
    badPath=clean;badPath.Path.push_back('\0');
    Check(Throws([&]{(void)PlanOne(badPath);}),"NUL source path rejected");
    auto badOwner=clean;badOwner.OwnerConfiguration.clear();
    Check(Throws([&]{(void)PlanOne(badOwner);}),"missing owner provenance rejected");
    auto duplicateId=Eligible(1);duplicateId.BackingIdentity=FileId(2);
    Check(Throws([&]{(void)PlanCheckpointArtifactReclamation({clean,duplicateId},7,Complete());}),"duplicate artifact GUID rejected");
    auto zeroOperation=clean;zeroOperation.CreationOperation=Id(0);
    Check(Throws([&]{(void)PlanOne(zeroOperation);}),"invalid operation identity cannot authorize reclaim");
    auto zeroArtifact=clean;zeroArtifact.Id="{00000000-0000-0000-0000-000000000000}";
    Check(Throws([&]{(void)PlanOne(zeroArtifact);}),"zero artifact GUID rejected");

    Check(Throws([&]{CheckpointArtifactCensus c=Complete();c.Dependencies[FileId(1)].emplace(FileId(1));(void)CheckpointReferencedClosure(c);}),
        "self dependency cycle rejected");
    Check(Throws([&]{CheckpointArtifactCensus c=Complete();c.Dependencies[FileId(1)].emplace(FileId(2));c.Dependencies[FileId(2)].emplace(FileId(1));(void)CheckpointReferencedClosure(c);}),
        "dependency DAG cycle rejected");
    Check(Throws([&]{CheckpointArtifactCensus c=Complete();c.Dependencies["bad"].emplace(FileId(2));(void)CheckpointReferencedClosure(c);}),
        "unknown backing identity in census rejected");
    Check(Throws([&]{std::vector<CheckpointArtifact> many;many.reserve(65537);auto a=Eligible(3);for(unsigned i=0;i<65537;++i){a.Id=Id(i+1);a.BackingIdentity=FileId(i+1);many.push_back(a);}(void)PlanCheckpointArtifactReclamation(many,7,Complete());}),
        "artifact inventory cap enforced");
    Check(Throws([&]{CheckpointArtifactCensus c=Complete();for(unsigned i=0;i<131073;++i)c.DirectReferences.emplace(FileId(i+1));(void)CheckpointReferencedClosure(c);}),
        "reference inventory cap enforced");
    Check(Throws([&]{CheckpointArtifactCensus c=Complete();auto& edges=c.Dependencies[FileId(1)];for(unsigned i=0;i<524289;++i)edges.emplace(FileId(i+2));(void)CheckpointReferencedClosure(c);}),
        "dependency edge cap enforced");
    auto parent=Eligible(101),crossVolumeChild=Eligible(102);
    crossVolumeChild.BackingIdentity.replace(0,1,"2");
    auto graph=Complete();
    graph.Dependencies[crossVolumeChild.BackingIdentity].emplace(parent.BackingIdentity);
    auto preview=[&](std::vector<std::string> const& ids,std::uint64_t expected=7)
    {return DescribeCheckpointArtifactSelection({parent,crossVolumeChild},graph,7,expected,ids);};
    auto report=preview({parent.Id});
    Check(report.at("ReadOnly")==true&&report.at("LedgerRevision")==7&&report.at("ProposedOrder").empty()&&
        report.at("Retained").at(0).at("Reason")=="RetainedArtifactDependency",
        "a cross-volume child outside the selection blocks the parent");
    report=preview({parent.Id,crossVolumeChild.Id});
    Check(report.at("ProposedOrder")==nlohmann::json::array({crossVolumeChild.Id,parent.Id})&&report.at("Retained").empty(),
        "selected cross-volume child is ordered before its parent");
    Check(report.dump().find("private-fixture")==std::string::npos&&report.dump().find(crossVolumeChild.BackingIdentity)==std::string::npos,
        "proposed order exposes no paths or backing identities");
    Check(Throws([&]{(void)preview({parent.Id},6);}),"wrong expected ledger revision is rejected before planning");
    graph.LedgerRevision=6;
    Check(preview({parent.Id}).at("ProposedOrder").empty(),"stale census cannot propose deletion");
    graph.LedgerRevision=7;graph.Complete=false;
    Check(preview({parent.Id,crossVolumeChild.Id}).at("ProposedOrder").empty(),"incomplete census cannot propose deletion");
    graph.Complete=true;crossVolumeChild.State=CheckpointArtifactState::PendingDelete;
    report=preview({parent.Id,crossVolumeChild.Id});
    Check(report.at("ProposedOrder").empty()&&report.at("Retained").size()==2,"pending-deletion child and its parent stay retained");

    nlohmann::json request={{"Version",1},{"Action","PreviewArtifactSelection"},{"ExpectedLedgerRevision",7},
        {"ArtifactIds",nlohmann::json::array({parent.Id})}};
    auto parsed=ParseCheckpointArtifactRequest(request);
    Check(IsCheckpointArtifactAction("PreviewArtifactSelection")&&parsed.Action==CheckpointArtifactAction::Preview&&
        parsed.ExpectedLedgerRevision==7&&parsed.Artifacts==std::vector<std::string>{parent.Id},
        "preview has a separate strictly revision-bound read-only operation");
    request["FilePath"]=parent.Path;
    Check(Throws([&]{(void)ParseCheckpointArtifactRequest(request);}),"preview does not accept a path");
    CheckpointArtifactBatch batch;
    batch.Retained.push_back({Id(200),"RetainedArtifactDependency",false,0});
    batch.Order={Id(201),Id(202),Id(203),Id(204)};
    std::vector<std::string> attempted;
    unsigned budgetProbes=0;
    auto failure=[](std::string const& id)
    {return nlohmann::json{{"Id",id},{"Outcome","PendingOrRetained"}};};
    auto results=ExecuteCheckpointArtifactBatch(batch,[&]{return ++budgetProbes<=2;},
        [&](std::string const& id)->nlohmann::json
        {
            attempted.push_back(id);
            if(id==Id(202))throw std::runtime_error("simulated failure after an attempt");
            return {{"Id",id},{"Outcome","Deleted"}};
        },failure);
    Check(attempted==std::vector<std::string>{Id(201),Id(202)}&&budgetProbes==3,
        "deadline latches once and never calls native attempt for the suffix");
    Check(results.size()==5&&results.at(0).at("Outcome")=="RetainedArtifactDependency"&&results.at(1).at("Outcome")=="Deleted"&&
        results.at(2).at("Outcome")=="PendingOrRetained","batch preserves dependency retention, success and ambiguous failed attempt");
    Check(results.at(3)==nlohmann::json{{"Id",Id(203)},{"Outcome","NotAttemptedDeadline"}}&&
        results.at(4)==nlohmann::json{{"Id",Id(204)},{"Outcome","NotAttemptedDeadline"}},"remaining IDs are reported explicitly without inference");
    attempted.clear();
    results=ExecuteCheckpointArtifactBatch(batch,[]{return false;},
        [&](std::string const& id){attempted.push_back(id);return failure(id);},failure);
    Check(attempted.empty()&&results.size()==5&&results.at(4).at("Outcome")=="NotAttemptedDeadline",
        "deadline before first attempt still produces one outcome per admitted ID");
    using Json=nlohmann::json;
    auto exactState=Json{{"BackingIdentity","1:state"},{"State","Live"},{"Origin","AcknowledgedCreation"},
        {"Exposure","ClosedManaged"},{"CreationFlushed",true},{"CreationOperation",Id(400)},
        {"Kind","MemoryState"},{"CreationTime",42},{"OwnerConfiguration","config"},
        {"Path","output"},{"VolumePath","volume-output"}};
    auto stateReceipt=[&](Json const& rows)
    {return MatchesCheckpointStateCreation(rows,Id(400),"config","output","volume-output","MemoryState",
        "1:state",42,[](auto const& first,auto const& second){return first==second;});};
    Check(stateReceipt(Json::array({exactState})),"exact flushed state artifact may remain pinned for publication");
    Check(!stateReceipt(Json::array({exactState,exactState})),"ambiguous physical ownership blocks state publication");
    for(auto const& bad:{Json{{"CreationOperation",Id(401)}},Json{{"Kind","RuntimeState"}},
        Json{{"Origin","Imported"}},Json{{"State","PendingDelete"}},Json{{"CreationFlushed",false}},
        Json{{"OwnerConfiguration","another VM"}},Json{{"Path","relocated"}},Json{{"VolumePath","another volume"}},
        Json{{"CreationTime",43}},Json{{"BackingIdentity","1:replaced"}},Json{{"Exposure","Unknown"}}})
    {
        auto alternate=exactState;alternate.update(bad);
        Check(!stateReceipt(Json::array({alternate})),"state publication refuses mismatched or incomplete artifact provenance");
    }
    std::cout<<"Checkpoint artifact graph tests: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
