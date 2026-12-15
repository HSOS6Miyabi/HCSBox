// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeLedger.h"
#include <openssl/sha.h>
#include <cassert>

using namespace NanaBox::GuestToolOwnedUpdate;
using namespace NanaBox::GuestToolOwnedUpdate::Ledger;
static StageDigest Hash(unsigned char const* bytes,std::size_t length)
{
    StageDigest result{};
    assert(SHA256(bytes,length,result.data()));
    return result;
}
template<class Action> void Refuse(Action action)
{
    bool refused=false;
    try{action();}catch(std::runtime_error const&){refused=true;}
    assert(refused);
}
struct Store
{
    Wire Disk{};
    bool Pending=false,FailWrite=false;
    void Advance(Record const& from,Record const& to)
    {
        if(Pending||Disk!=Encode(from,Hash)||!CanAdvance(from,to))
            throw std::runtime_error("stale operation");
        if(FailWrite){Pending=true;throw std::runtime_error("interrupted write");}
        Disk=Encode(to,Hash);
    }
};

int main()
{
    Record start{};
    start.Runtime[0]=1;start.Job[0]=2;start.Operation[1]=3;start.Manifest[0]=4;start.Package[0]=5;
    start.PriorCore[0]=6;start.TargetCore[0]=7;start.WorkerImage=start.PriorCore;
    start.Owner={0x123456789abcdef0ull,0xace0badaf0efafe1ull};
    start.Revision=1;
    assert(Valid(start));
    auto const encoded=Encode(start,Hash);
    assert(Encode(Decode(encoded,Hash),Hash)==encoded);
    auto corrupt=encoded;corrupt[94]^=1;
    Refuse([&]{(void)Decode(corrupt,Hash);});
    auto wrongVersion=encoded;wrongVersion[7]=2;
    auto versionDigest=Hash(wrongVersion.data(),BodySize);
    std::copy(versionDigest.begin(),versionDigest.end(),wrongVersion.begin()+BodySize);
    Refuse([&]{(void)Decode(wrongVersion,Hash);});
    auto padding=encoded;padding[BodySize-1]=1;
    auto digest=Hash(padding.data(),BodySize);
    std::copy(digest.begin(),digest.end(),padding.begin()+BodySize);
    Refuse([&]{(void)Decode(padding,Hash);});
    auto noUpdate=start;noUpdate.TargetCore=start.PriorCore;
    Refuse([&]{(void)Encode(noUpdate,Hash);});

    auto next=[](Record r,Phase phase){r.State=phase;++r.Revision;return r;};
    auto verified=next(start,Phase::WorkerVerified);
    verified.Worker={44,65};
    const auto exit=next(verified,Phase::ExitRequested);
    const auto stopped=next(exit,Phase::OwnerStopped);
    const auto intent=next(stopped,Phase::Applying);
    auto updated=next(intent,Phase::Applied);updated.ObservedCore=start.TargetCore;
    auto restored=next(intent,Phase::Restored);restored.ObservedCore=start.PriorCore;
    const auto restart=next(updated,Phase::RestartingApplied);
    auto finish=next(restart,Phase::CompleteApplied);finish.ResultOwner={start.Owner.Pid,90};
    auto rollbackRestart=next(restored,Phase::RestartingRestored);
    auto rollback=next(rollbackRestart,Phase::CompleteRestored);rollback.ResultOwner={50,92};

    assert(CanAdvance(start,verified)&&CanAdvance(verified,exit)&&CanAdvance(exit,stopped)&&CanAdvance(stopped,intent));
    assert(CanAdvance(intent,updated)&&CanAdvance(intent,restored)&&CanAdvance(updated,restart)&&CanAdvance(restart,finish));
    assert(CanAdvance(restored,rollbackRestart)&&CanAdvance(rollbackRestart,rollback));
    for(auto alter:{
        +[](Record& r){++r.Runtime[0];},+[](Record& r){++r.Job[0];},
        +[](Record& r){++r.Owner.Creation;},+[](Record& r){++r.Worker.Creation;},
        +[](Record& r){++r.Package[0];},+[](Record& r){++r.Manifest[0];},+[](Record& r){++r.Operation[1];},
        +[](Record& r){++r.TargetCore[0];},+[](Record& r){++r.Revision;}
    })
    {
        auto changed=intent;alter(changed);assert(!CanAdvance(stopped,changed));
    }
    assert(!CanAdvance(stopped,updated)&&!CanAdvance(finish,next(finish,Phase::RecoveryRequired)));
    assert(!CanAdvance(restart,next(restart,Phase::RestartingApplied)));
    auto staleResult=finish;staleResult.ResultOwner=start.Owner;
    assert(!CanAdvance(restart,staleResult));
    assert(Inspect(start,{},start.Owner,start.PriorCore,false)==Status::PendingObserved);
    assert(Inspect(verified,verified.Worker,start.Owner,start.PriorCore,false)==Status::PendingObserved);
    assert(Inspect(intent,{}, {},start.PriorCore,false)==Status::RecoveryRequired); // dead worker
    assert(Inspect(intent,{44,66},{},start.PriorCore,false)==Status::RecoveryRequired); // recycled PID
    assert(Inspect(intent,intent.Worker,{},start.PriorCore,true)==Status::RecoveryRequired); // pending torn write
    assert(Inspect(intent,intent.Worker,start.Owner,start.PriorCore,false)==Status::RecoveryRequired);
    assert(Inspect(restart,restart.Worker,{},start.TargetCore,false)==Status::PendingObserved);
    assert(Inspect(restart,{}, {},start.TargetCore,false)==Status::RecoveryRequired); // ambiguous start
    assert(Inspect(finish,{},finish.ResultOwner,start.TargetCore,false)==Status::AppliedObserved);
    assert(Inspect(finish,{},finish.ResultOwner,start.PriorCore,false)==Status::RecoveryRequired);
    assert(Inspect(finish,{},start.Owner,start.TargetCore,false)==Status::RecoveryRequired);
    assert(Inspect(rollback,{},rollback.ResultOwner,start.PriorCore,false)==Status::RollbackObserved);
    auto restoredNoStart=next(restored,Phase::RestoredWithoutRestart);
    const CoreObservation verifiedStopped{CoreState::ConfirmedStopped,{}};
    assert(CanAdvance(restored,restoredNoStart)&&Terminal(restoredNoStart.State));
    assert(!CanAdvance(restoredNoStart,next(restoredNoStart,Phase::RestartingRestored)));
    assert(!CanAdvance(rollbackRestart,next(rollbackRestart,Phase::RestoredWithoutRestart)));
    assert(!CleanupEligible(restoredNoStart,restoredNoStart.Worker,restoredNoStart.WorkerImage,false));
    assert(Decode(Encode(restoredNoStart,Hash),Hash).State==Phase::RestoredWithoutRestart);
    assert(InspectWithService(restoredNoStart,{},verifiedStopped,start.PriorCore,false)==Status::PriorRestoredStartUntried);
    assert(InspectWithService(restored,{},verifiedStopped,start.PriorCore,false)==Status::PriorRestoredStartUntried);
    assert(InspectWithService(rollbackRestart,{},verifiedStopped,start.PriorCore,false)==Status::PriorRestoredStartUncertain);
    assert(InspectWithService(restoredNoStart,{},{},start.PriorCore,false)==Status::RecoveryRequired);
    assert(InspectWithService(restoredNoStart,{},verifiedStopped,start.TargetCore,false)==Status::RecoveryRequired);
    assert(InspectWithService(restoredNoStart,{},verifiedStopped,start.PriorCore,true)==Status::RecoveryRequired);
    assert(InspectWithService(restoredNoStart,{},{CoreState::Running,{}},start.PriorCore,false)==Status::RecoveryRequired);
    assert(CleanupEligible(finish,finish.Worker,finish.WorkerImage,false));
    assert(!CleanupEligible(finish,{},{},false));
    assert(!CleanupEligible(finish,{finish.Worker.Pid,finish.Worker.Creation+1},finish.WorkerImage,false));
    assert(!CleanupEligible(finish,finish.Worker,finish.TargetCore,false));
    assert(!CleanupEligible(finish,finish.Worker,finish.WorkerImage,true));
    assert(!CleanupEligible(restart,restart.Worker,restart.WorkerImage,false));
    auto unused=next(stopped,Phase::Unused);
    assert(CanAdvance(stopped,unused)&&Inspect(unused,{},{},start.PriorCore,false)==Status::Unused);
    assert(!CanAdvance(unused,intent));

    Store journal{Encode(stopped,Hash)};
    unsigned effects=0;
    journal.FailWrite=true;
    Refuse([&]{SaveThen(journal,stopped,intent,[&]{++effects;});});
    assert(effects==0&&journal.Pending&&Decode(journal.Disk,Hash).State==Phase::OwnerStopped);
    journal={Encode(stopped,Hash)}; // independent other test job fixture
    Refuse([&]{SaveThen(journal,stopped,intent,[&]
    {
        ++effects;
        assert(Decode(journal.Disk,Hash).State==Phase::Applying);
        throw std::runtime_error("worker died after beginning file replacement");
    });});
    assert(effects==1&&Decode(journal.Disk,Hash).State==Phase::Applying);
    Refuse([&]{SaveThen(journal,stopped,intent,[&]{++effects;});});
    assert(effects==1); // parent restart cannot repeat the effect
    auto beforeRestart=Store{Encode(updated,Hash)};
    Refuse([&]{SaveThen(beforeRestart,updated,restart,[&]
    {
        ++effects;
        assert(Decode(beforeRestart.Disk,Hash).State==Phase::RestartingApplied);
        throw std::runtime_error("lost service start observation");
    });});
    Refuse([&]{SaveThen(beforeRestart,updated,restart,[&]{++effects;});});
    assert(effects==2&&Inspect(Decode(beforeRestart.Disk,Hash),{},{},start.TargetCore,false)==Status::RecoveryRequired);
}
