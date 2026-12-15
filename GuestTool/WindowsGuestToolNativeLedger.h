// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeStage.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>

namespace NanaBox::GuestToolOwnedUpdate::Ledger
{
    using Id=std::array<unsigned char,16>;
    struct Process
    {
        std::uint64_t Pid=0,Creation=0;
        bool operator==(Process const& other)const noexcept
        {return Pid==other.Pid&&Creation==other.Creation;}
    };
    inline bool Known(Process p) noexcept {return p.Pid&&p.Creation;}
    inline bool Empty(Process p) noexcept {return p==Process{};}

    enum class Phase:unsigned char
    {
        Reserved=1,WorkerVerified,ExitRequested,OwnerStopped,Applying,
        Applied,Restored,RestartingApplied,RestartingRestored,
        CompleteApplied,CompleteRestored,Unused,RecoveryRequired,RestoredWithoutRestart
    };

    struct Record
    {
        Id Runtime{},Job{};
        StageDigest Operation{},Manifest{},Package{},PriorCore{},TargetCore{},WorkerImage{},ObservedCore{};
        Process Owner{},Worker{},ResultOwner{};
        std::uint64_t Revision=0;
        Phase State=Phase::Reserved;
    };
    inline bool Complete(Phase s)noexcept{return s==Phase::CompleteApplied||s==Phase::CompleteRestored;}
    inline bool Terminal(Phase s)noexcept{return Complete(s)||s==Phase::Unused||s==Phase::RecoveryRequired||s==Phase::RestoredWithoutRestart;}

    inline bool Valid(Record const& r)noexcept
    {
        const auto p=r.State;
        if(p<Phase::Reserved||p>Phase::RestoredWithoutRestart||r.Runtime==Id{}||r.Job==Id{}||
           r.Operation==StageDigest{}||r.Manifest==StageDigest{}||r.Package==StageDigest{}||
           r.PriorCore==StageDigest{}||r.TargetCore==StageDigest{}||r.PriorCore==r.TargetCore||r.WorkerImage!=r.PriorCore||
           !Known(r.Owner)||!r.Revision)
            return false;
        if(p==Phase::Reserved)
        {if(r.Revision!=1||!Empty(r.Worker))return false;}
        else if(r.Revision<2)return false;
        else if(p==Phase::Unused||p==Phase::RecoveryRequired)
        {if(!Empty(r.Worker)&&(!Known(r.Worker)||r.Worker==r.Owner))return false;}
        else if(!Known(r.Worker)||r.Worker==r.Owner)return false;
        if(Complete(p))
        {
            if(!Known(r.ResultOwner)||r.ResultOwner==r.Owner||r.ResultOwner==r.Worker)return false;
        }
        else if(!Empty(r.ResultOwner))return false;
        if(p==Phase::Applied||p==Phase::RestartingApplied||p==Phase::CompleteApplied)
            return r.ObservedCore==r.TargetCore;
        if(p==Phase::Restored||p==Phase::RestartingRestored||p==Phase::CompleteRestored||p==Phase::RestoredWithoutRestart)
            return r.ObservedCore==r.PriorCore;
        return r.ObservedCore==StageDigest{};
    }

    inline bool SameJob(Record const& a,Record const& b)noexcept
    {
        return a.Runtime==b.Runtime&&a.Job==b.Job&&a.Operation==b.Operation&&
            a.Manifest==b.Manifest&&a.Package==b.Package&&a.PriorCore==b.PriorCore&&
            a.TargetCore==b.TargetCore&&a.WorkerImage==b.WorkerImage&&a.Owner==b.Owner;
    }

    inline bool CanAdvance(Record const& before,Record const& after)noexcept
    {
        if(!Valid(before)||!Valid(after)||!SameJob(before,after)||Terminal(before.State)||
           before.Revision==UINT64_MAX||after.Revision!=before.Revision+1)
            return false;
        const auto from=before.State,to=after.State;
        if(to!=Phase::WorkerVerified&&!(before.Worker==after.Worker))return false;
        if(to==Phase::RecoveryRequired)return true;
        if(to==Phase::Unused)return from==Phase::Reserved||from==Phase::WorkerVerified||
            from==Phase::ExitRequested||from==Phase::OwnerStopped;
        switch(from)
        {
        case Phase::Reserved:return to==Phase::WorkerVerified;
        case Phase::WorkerVerified:return to==Phase::ExitRequested;
        case Phase::ExitRequested:return to==Phase::OwnerStopped;
        case Phase::OwnerStopped:return to==Phase::Applying;
        case Phase::Applying:return to==Phase::Applied||to==Phase::Restored;
        case Phase::Applied:return to==Phase::RestartingApplied;
        case Phase::Restored:return to==Phase::RestartingRestored||to==Phase::RestoredWithoutRestart;
        case Phase::RestartingApplied:return to==Phase::CompleteApplied;
        case Phase::RestartingRestored:return to==Phase::CompleteRestored;
        default:return false;
        }
    }

    // Fixed-sized big-endian encoding. The trailing digest is corruption
    // evidence, not authentication: only a SYSTEM-owned protected store may
    // be authoritative. Never accept a record from a remote or unowned path.
    inline constexpr std::size_t BodySize=8+2*16+7*32+7*8+8,WireSize=BodySize+32;
    using Wire=std::array<unsigned char,WireSize>;
    template<class Hash> Wire Encode(Record const& r,Hash hash)
    {
        if(!Valid(r))throw std::runtime_error("Invalid native update ledger record");
        Wire bytes{'N','B','U','L','E','D','G',1};
        auto out=bytes.begin()+8;
        auto blob=[&](auto const& data){out=std::copy(data.begin(),data.end(),out);};
        auto word=[&](std::uint64_t value)
        {for(unsigned i=0;i<8;++i)*out++=static_cast<unsigned char>(value>>(56-i*8));};
        blob(r.Runtime);blob(r.Job);blob(r.Operation);blob(r.Manifest);blob(r.Package);blob(r.PriorCore);
        blob(r.TargetCore);blob(r.WorkerImage);blob(r.ObservedCore);
        word(r.Owner.Pid);word(r.Owner.Creation);word(r.Worker.Pid);word(r.Worker.Creation);
        word(r.ResultOwner.Pid);word(r.ResultOwner.Creation);word(r.Revision);
        *out++=static_cast<unsigned char>(r.State);
        auto const digest=hash(bytes.data(),BodySize);
        std::copy(digest.begin(),digest.end(),bytes.begin()+BodySize);
        return bytes;
    }
    template<class Hash> Record Decode(Wire const& bytes,Hash hash)
    {
        const auto digest=hash(bytes.data(),BodySize);
        constexpr std::array<unsigned char,8> magic{'N','B','U','L','E','D','G',1};
        if(!std::equal(magic.begin(),magic.end(),bytes.begin())||
           !std::equal(digest.begin(),digest.end(),bytes.begin()+BodySize))
            throw std::runtime_error("Corrupt or unrecognized native update ledger");
        Record r;
        auto in=bytes.begin()+8;
        auto blob=[&](auto& data){std::copy_n(in,data.size(),data.begin());in+=data.size();};
        auto word=[&]
        {
            std::uint64_t value=0;
            for(unsigned i=0;i<8;++i)value=(value<<8)|*in++;
            return value;
        };
        blob(r.Runtime);blob(r.Job);blob(r.Operation);blob(r.Manifest);blob(r.Package);blob(r.PriorCore);
        blob(r.TargetCore);blob(r.WorkerImage);blob(r.ObservedCore);
        r.Owner={word(),word()};r.Worker={word(),word()};r.ResultOwner={word(),word()};r.Revision=word();
        r.State=static_cast<Phase>(*in++);
        if(!Valid(r)||!std::all_of(in,bytes.begin()+BodySize,[](unsigned char c){return !c;}))
            throw std::runtime_error("Invalid native update ledger fields");
        return r;
    }

    // Integration point for the disabled owner/worker lifecycle: write the
    // intent revision before asking SCM to exit/start, or replacing files.
    // A failed callback deliberately leaves the persisted ambiguous intent.
    template<class Store,class Effect>
    void SaveThen(Store& store,Record const& before,Record const& intent,Effect effect)
    {
        if(!CanAdvance(before,intent)||(intent.State!=Phase::ExitRequested&&intent.State!=Phase::Applying&&
            intent.State!=Phase::RestartingApplied&&intent.State!=Phase::RestartingRestored))
            throw std::runtime_error("Invalid native update side-effect intent");
        store.Advance(before,intent);
        effect();
    }

    inline bool CleanupEligible(Record const& record,Process verifiedExitedWorker,
        StageDigest const& actualWorkerImage,bool interruptedWrite)noexcept
    {
        return !interruptedWrite&&Valid(record)&&Complete(record.State)&&Known(verifiedExitedWorker)&&
            verifiedExitedWorker==record.Worker&&actualWorkerImage==record.WorkerImage;
    }

    enum class Status { PendingObserved, AppliedObserved, RollbackObserved, Unused, RecoveryRequired,
        PriorRestoredStartUntried, PriorRestoredStartUncertain };
    enum class CoreState { Unknown, ConfirmedStopped, Running };
    struct CoreObservation { CoreState State=CoreState::Unknown; Process Identity{}; };
    inline Status InspectWithService(Record const& r,Process observedWorker,CoreObservation observed,
        StageDigest const& installed,bool interruptedWrite)noexcept
    {
        if(interruptedWrite||!Valid(r)||r.State==Phase::RecoveryRequired)return Status::RecoveryRequired;
        if((observed.State==CoreState::Running&&!Known(observed.Identity))||
           (observed.State!=CoreState::Running&&!Empty(observed.Identity)))
            return Status::RecoveryRequired;
        const auto observedCore=observed.Identity;
        if(observed.State==CoreState::ConfirmedStopped&&installed==r.PriorCore)
        {
            if(r.State==Phase::Restored||r.State==Phase::RestoredWithoutRestart)
                return Status::PriorRestoredStartUntried;
            if(r.State==Phase::RestartingRestored&&!(observedWorker==r.Worker))
                return Status::PriorRestoredStartUncertain;
        }
        if(r.State==Phase::RestoredWithoutRestart)return Status::RecoveryRequired;
        if(r.State==Phase::Unused)return installed==r.PriorCore?Status::Unused:Status::RecoveryRequired;
        if(Complete(r.State))
        {
            if(!(observedCore==r.ResultOwner)||installed!=r.ObservedCore)return Status::RecoveryRequired;
            return r.State==Phase::CompleteApplied?Status::AppliedObserved:Status::RollbackObserved;
        }
        if(r.State==Phase::Reserved&&observedCore==r.Owner&&installed==r.PriorCore)return Status::PendingObserved;
        if(Known(r.Worker)&&observedWorker==r.Worker)
        {
            if((r.State==Phase::WorkerVerified||r.State==Phase::ExitRequested||r.State==Phase::OwnerStopped)&&
               installed!=r.PriorCore)return Status::RecoveryRequired;
            if(r.State==Phase::Applying&&installed!=r.PriorCore&&installed!=r.TargetCore)
                return Status::RecoveryRequired;
            if(r.ObservedCore!=StageDigest{}&&installed!=r.ObservedCore)return Status::RecoveryRequired;
            if(r.State>=Phase::OwnerStopped&&observedCore==r.Owner)return Status::RecoveryRequired;
            return Status::PendingObserved;
        }
        return Status::RecoveryRequired;
    }
    // No process observation is not proof of SCM Stopped/PID=0. Callers
    // needing a precise untried/uncertain report must supply that proof.
    inline Status Inspect(Record const& r,Process worker,Process core,
        StageDigest const& installed,bool interruptedWrite)noexcept
    {
        const auto state=Known(core)?CoreState::Running:CoreState::Unknown;
        return InspectWithService(r,worker,{state,core},installed,interruptedWrite);
    }
}
