// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "CheckpointArtifactGraph.h"
#include <cstdio>
#include <iostream>

using namespace NanaBox;
namespace
{
    int Checks=0,Failures=0;
    void Check(bool value,char const* name){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<name<<"\n";}}
    template<class F> bool Throws(F&& f){try{f();return false;}catch(std::exception const&){return true;}}
    std::string Id(unsigned n){char b[37];std::snprintf(b,sizeof(b),"00000000-0000-0000-0000-%012u",n);return b;}
    std::string FileId(unsigned n){char b[64];std::snprintf(b,sizeof(b),"1:%032x",n);return b;}
    CheckpointArtifact Artifact()
    {
        CheckpointArtifact a;a.Id=Id(1);a.Path="C:\\synthetic\\artifact.vhdx";a.StorageRoot="C:\\synthetic";
        a.BackingIdentity=FileId(1);a.OwnerConfiguration=Id(900);a.CreationOperation=Id(1001);a.RetirementOperation=Id(2001);
        a.Origin=CheckpointArtifactOrigin::AcknowledgedCreation;a.Exposure=CheckpointArtifactExposure::ClosedManaged;
        a.State=CheckpointArtifactState::Retired;a.CreationFlushed=true;a.CreationTime=10;a.RetiredWriteTime=20;
        a.RetiredChangeTime=21;a.RetiredLength=4096;return a;
    }
    CheckpointArtifactCensus Idle(){CheckpointArtifactCensus c;c.Complete=true;c.LedgerRevision=4;return c;}
    CheckpointArtifactDecision Plan(CheckpointArtifact const& a,CheckpointArtifactCensus const& c)
    {return PlanCheckpointArtifactReclamation({a},4,c).at(0);}
}
int main()
{
    auto a=Artifact();auto idle=Idle();
    Check(Plan(a,idle).Reclaimable,"idle census permits an otherwise proven unreferenced retired owner");

    // A live lease is represented by its physical identity in the census. The
    // planner intentionally does not trust caller-provided lease state.
    auto liveLeaseReference=Idle();liveLeaseReference.DirectReferences.emplace(a.BackingIdentity);
    Check(Plan(a,liveLeaseReference).Reason=="ReferencedByActiveSnapshotRamJournalOrExternalChain",
        "a census identity referenced by a live lease fails closed");

    auto unknownJournal=Artifact();unknownJournal.State=CheckpointArtifactState::PendingDelete;
    Check(Plan(unknownJournal,idle).Reason=="RecoverProtectedDeletionJournal",
        "unknown pending journal remains protected for explicit recovery");

    auto missingOwner=Artifact();missingOwner.OwnerConfiguration.clear();
    Check(Throws([&]{(void)Plan(missingOwner,idle);}),"missing owner configuration is rejected");

    auto unknownCreate=Artifact();unknownCreate.CreationOperation.clear();
    Check(Plan(unknownCreate,idle).Reason=="UnknownCreationOrRetirementProvenance",
        "missing creation operation cannot prove ownership");
    auto unknownRetire=Artifact();unknownRetire.RetirementOperation="not-a-guid";
    Check(Throws([&]{(void)Plan(unknownRetire,idle);}),"malformed retirement operation is rejected");

    // The pure graph can detect an ambiguous physical identity, but cannot
    // observe whether an on-disk object was replaced after census. That is
    // checked by the Windows handle-based ProbeOriginal/DispositionLease path.
    auto duplicateBacking=Artifact();auto other=duplicateBacking;other.Id=Id(2);
    auto shared=Idle();other.BackingIdentity=duplicateBacking.BackingIdentity;
    auto ambiguous=PlanCheckpointArtifactReclamation({duplicateBacking,other},4,shared);
    Check(!ambiguous[0].Reclaimable&&!ambiguous[1].Reclaimable&&ambiguous[0].Reason=="AmbiguousBackingFileOwnership",
        "duplicate backing identity is conservatively retained as ambiguous ownership");

    std::cout<<"Checkpoint artifact reference guard tests: "<<Checks<<" checks, "<<Failures<<" failures\n";
    return Failures?1:0;
}
