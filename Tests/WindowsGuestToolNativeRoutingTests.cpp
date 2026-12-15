// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsGuestToolNativeRouting.h"
#include <cassert>
namespace Native=NanaBox::GuestToolOwnedUpdate;
namespace Route=Native::Routing;
int main()
{
    static_assert(!Route::Enabled);
    static_assert(Route::ExactStatus(Route::Resource,"Status",true,true));
    static_assert(!Route::ExactStatus("GuestPackage","Commit",true,true));
    static_assert(!Route::ExactStatus(Route::Resource,"Commit",true,true));
    static_assert(!Route::ExactStatus(Route::Resource,"Status",false,true));
    static_assert(!Route::ExactStatus(Route::Resource,"Status",true,false));
    Native::Ledger::Record job;
    job.Runtime[0]=1;job.Job[0]=2;job.Operation[0]=3;job.Manifest[0]=4;job.Package[0]=5;
    job.PriorCore[0]=6;job.WorkerImage=job.PriorCore;job.TargetCore[0]=7;
    job.Owner={10,11};job.Worker={12,13};job.Revision=2;job.State=Native::Ledger::Phase::WorkerVerified;
    Native::Transport::Binding local{};local.Runtime=job.Runtime;local.Peer.KernelAuthenticatedParent=true;
    local.Peer.Connection[0]=8;
    Native::Transport::Frame offer{job.Runtime,{{job.Operation,job.Manifest,10,11},{}}};
    offer.Receipt.Challenge[0]=9;
    Native::Ledger::Id epoch{},generation{};epoch[0]=17;generation[0]=33;
    const Route::GuestEvidence verified{Route::IndependentIncarnation{epoch,job.Owner},generation};
    const Route::GuestEvidence generationOnly{std::nullopt,generation};
    const Route::GuestEvidence noGeneration{verified.Incarnation,std::nullopt};
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,{}));
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,generationOnly));
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,noGeneration));
    auto changedGeneration=verified;(*changedGeneration.VmGeneration)[0]++;
    auto changedEpoch=verified;changedEpoch.Incarnation->Epoch[0]++;
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,changedGeneration));
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,changedEpoch));
    assert(Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,verified));
    auto fake=local;fake.Runtime[0]=10;assert(!Route::MayOffer(fake,offer,job,job.Owner,job.Worker,verified,verified));
    fake=local;fake.Peer.KernelAuthenticatedParent=false;assert(!Route::MayOffer(fake,offer,job,job.Owner,job.Worker,verified,verified));
    fake=local;fake.Peer.Connection={};assert(!Route::MayOffer(fake,offer,job,job.Owner,job.Worker,verified,verified));
    assert(!Route::MayOffer(local,offer,job,{10,1},job.Worker,verified,verified));
    assert(!Route::MayOffer(local,offer,job,job.Owner,{12,5},verified,verified));
    auto wrong=offer;wrong.Receipt.Operation.ManifestHash[0]^=1;
    assert(!Route::MayOffer(local,wrong,job,job.Owner,job.Worker,verified,verified));
    wrong=offer;wrong.Receipt.Operation.OwnerCreationTime++;
    assert(!Route::MayOffer(local,wrong,job,job.Owner,job.Worker,verified,verified));
    job.State=Native::Ledger::Phase::ExitRequested;
    assert(!Route::MayOffer(local,offer,job,job.Owner,job.Worker,verified,verified));
}
