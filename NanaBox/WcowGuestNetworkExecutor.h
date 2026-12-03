// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestNetworkPlan.h"
#include <functional>

namespace NanaBox::WcowGuestNetworking
{
struct Backend
{
    virtual ~Backend()=default;
    virtual void Check(Admission const&,bool forMapping)=0;
    // Returns only after real native HCS operation completion reports S_OK.
    // Any submission failure/timeout/ambiguous result throws with Pending kept.
    virtual void Modify(Json const& request)=0;
};
struct Journal
{
    virtual ~Journal()=default;
    virtual Json Read(std::string const& receipt)=0;
    virtual void Cas(std::string const& receipt,Json const& expected,Json const& next)=0;
};
class Executor
{
    Backend& Native;Journal& Log;
    void Save(Admission const& a,Json& state,Json next)
    {Log.Cas(a.Receipt,state,next);state=std::move(next);}
    Json State(Admission const& a)
    {
        Validate(a);auto state=Log.Read(a.Receipt);
        Require(state.is_object()&&state.at("Version")==1&&state.at("Identity")==Identity(a),"Guest network receipt belongs to another parent/child/epoch");
        Require(state.at("Pending").is_null(),"Unknown guest/host network outcome retains its pending request; replay and cleanup are forbidden");
        Require(Number(state.at("Applied"))<=AddPlan(a).size(),"Invalid acknowledged mapping prefix");return state;
    }
    void Continue(Admission const& a,Json state)
    {
        Require(state.at("Phase")=="Mapping","Only acknowledged Mapping can continue");auto plan=AddPlan(a);auto count=static_cast<std::size_t>(Number(state.at("Applied")));
        for(std::size_t i=count;i<plan.size();++i)
        {
            Native.Check(a,true);auto next=state;next["Pending"]={{"Direction","Add"},{"Index",i},{"Kind",plan[i].Kind},{"Request",plan[i].Request}};
            Save(a,state,next);Native.Modify(plan[i].Request);Native.Check(a,true);
            next=state;next["Pending"]=nullptr;next["Applied"]=i+1;Save(a,state,next);
        }
        auto next=state;next["Phase"]="Mapped";Save(a,state,next);
    }
public:
    Executor(Backend& native,Journal& log):Native(native),Log(log){}
    void Begin(Admission const& a)
    {
        (void)AddPlan(a);Native.Check(a,true);Json state=nullptr;
        Require(Log.Read(a.Receipt).is_null(),"Existing network journal requires explicit observation/resume; Begin never repeats native work");
        Json next={{"Version",1},{"Identity",Identity(a)},{"Phase","Mapping"},{"Applied",0},{"Pending",nullptr},{"CleanupIndex",0}};
        Save(a,state,next);Continue(a,state);
    }
    void ResumeAcknowledged(Admission const& a)
    {Native.Check(a,true);Continue(a,State(a));}
    Json Mapped(Admission const& a)
    {Native.Check(a,false);return MappingProof(a,State(a));}
    // Child absence is re-proved before every cleanup effect; a guest bridge
    // failure is never translated into successful deletion on a live parent.
    void Release(Admission const& a,std::function<void()> requireExactChildAbsent)
    {
        Require(static_cast<bool>(requireExactChildAbsent),"Exact child-absence proof is required");
        requireExactChildAbsent();Native.Check(a,false);auto state=State(a);auto phase=state.at("Phase").get<std::string>();
        if(phase=="Released")return;
        Require(phase=="Mapped"||phase=="Mapping"||phase=="Releasing","Network mapping cannot be cleaned up from this phase");
        auto plan=CleanupPlan(a,static_cast<std::size_t>(Number(state.at("Applied"))));auto index=static_cast<std::size_t>(Number(state.at("CleanupIndex")));
        Require(index<=plan.size(),"Invalid cleanup prefix");
        if(phase!="Releasing"){auto next=state;next["Phase"]="Releasing";Save(a,state,next);}
        for(;index<plan.size();++index)
        {
            requireExactChildAbsent();Native.Check(a,false);auto next=state;
            next["Pending"]={{"Direction","Remove"},{"Index",index},{"Kind",plan[index].Kind},{"Request",plan[index].Request}};
            Save(a,state,next);Native.Modify(plan[index].Request);Native.Check(a,false);requireExactChildAbsent();
            next=state;next["Pending"]=nullptr;next["CleanupIndex"]=index+1;Save(a,state,next);
        }
        auto next=state;next["Phase"]="Released";Save(a,state,next);
    }
    Json ReadState(Admission const& a){return State(a);}
};
}
