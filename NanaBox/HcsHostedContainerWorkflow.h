// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemDependencies.h"
namespace NanaBox::HostedSystems
{
// Effects seam is intentionally shared by the real mapper/HCS adapter and the
// independent fault-injection harness. No implementation retries native work.
struct ChildEffects
{
    virtual ~ChildEffects()=default;
    virtual void CheckParent()=0;
    virtual MountedStorage Mount(std::string const& durableReceipt)=0;
    virtual Json Create(MountedStorage const&)=0;
    virtual Json Observe()=0;
    virtual Json Control(std::string const& action)=0;
    virtual void Release(std::string const& receipt)=0;
    virtual void RequireStagedMount(std::string const&)
    {throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));}
    virtual void ReleaseStagedMount(std::string const&)
    {throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));}
};
struct DependencyPersistence
{
    virtual ~DependencyPersistence()=default;
    virtual void Save(Dependencies const&)=0;
};
class StoreDependencyPersistence final:public DependencyPersistence
{
    HcsLayers::Store& Store;
public:
    explicit StoreDependencyPersistence(HcsLayers::Store& store):Store(store){}
    void Save(Dependencies const& value)override{value.Publish(Store);}
};
class ChildLifecycle
{
    Dependencies& State;DependencyPersistence& Disk;ChildEffects& Effects;
    void Save(){Disk.Save(State);}
    void Publish(Dependencies next)
    {
        Disk.Save(next);
        State=std::move(next);
    }
    void Complete(std::string const& child,std::string const& nonce,bool absent,bool released,std::string const& receipt)
    {
        auto next=State;next.Complete(child,nonce,absent,released,receipt);
        // If the atomic publication fails, do not replace a possibly committed
        // Released record with Uncertain whose original receipt has been cleared.
        Publish(std::move(next));
    }
    void RequireAbsent()
    {
        Effects.CheckParent();
        if(!Effects.Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        Effects.CheckParent();
    }
    void FinishRelease(std::string const& child,std::string const& nonce,std::string const& receipt)
    {
        try{RequireAbsent();}
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
        auto next=State;
        if(next.BeginCleanup(child,nonce))Publish(std::move(next));
        try
        {
            Effects.CheckParent();
            if(State.Child(child).at("Action")=="CancelAttach")Effects.ReleaseStagedMount(receipt);
            else Effects.Release(receipt);
            RequireAbsent();
        }
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
        Complete(child,nonce,true,true,"");
    }
public:
    ChildLifecycle(Dependencies& state,DependencyPersistence& disk,ChildEffects& effects)
        :State(state),Disk(disk),Effects(effects){}
    Json Create(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
        std::vector<std::string> const& resources,std::string const& receipt)
    {
        Effects.CheckParent();auto nonce=State.Attach(parent,child,epoch,resources);
        State.BindMountReceipt(child,nonce,receipt);Save();
        auto mounted=[&]()
        {
            try{auto value=Effects.Mount(receipt);Effects.CheckParent();return value;}
            catch(...){State.MarkUncertain(child,nonce);Save();throw;}
        }();
        Complete(child,nonce,true,false,receipt);
        nonce=State.Begin(child,epoch,parent,"Create");Save();
        Json result;
        try{result=Effects.Create(mounted);Effects.CheckParent();}
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
        Complete(child,nonce,false,false,receipt);return result;
    }
    Json Control(ParentIdentity const& parent,std::string const& child,std::string const& epoch,std::string const& action)
    {
        if(action!="Start"&&action!="Stop"&&action!="Terminate")throw winrt::hresult_invalid_argument();
        Effects.CheckParent();auto receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto nonce=State.Begin(child,epoch,parent,action=="Terminate"?"Stop":action);Save();
        Json result;
        try{result=Effects.Control(action);Effects.CheckParent();}
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
        if(action!="Start")FinishRelease(child,nonce,receipt);
        else Complete(child,nonce,false,false,receipt);
        return result;
    }
    void Delete(ParentIdentity const& parent,std::string const& child,std::string const& epoch)
    {
        Effects.CheckParent();auto receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto nonce=State.Begin(child,epoch,parent,"Delete");Save();
        FinishRelease(child,nonce,receipt);
    }
    void RecoverRelease(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
        std::string const& nonce)
    {
        Effects.CheckParent();
        auto receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto next=State;if(next.ResumeRelease(child,epoch,parent,nonce))Publish(std::move(next));
        // Resume only the exact retained provider cleanup. Native Stop/Create
        // is never reissued, and each provider still fences unknown results.
        FinishRelease(child,nonce,receipt);
    }
    void RecoverStagedMount(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
        std::string const& retainedIntent,StagedMountRecovery mode)
    {
        RequireAbsent();
        if(mode==StagedMountRecovery::ResumeRelease)
        {
            if(State.Child(child).at("Action")!="CancelAttach")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            RecoverRelease(parent,child,epoch,retainedIntent);
            return;
        }
        if(mode!=StagedMountRecovery::VerifyAndRelease)throw winrt::hresult_invalid_argument();
        auto const receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto next=State;auto nonce=next.BeginCancelAttach(child,epoch,parent,retainedIntent);
        // Do not publish cleanup authority for a missing, partial or
        // ambiguous mount. This readback also validates the exact provider.
        Effects.RequireStagedMount(receipt);
        RequireAbsent();
        Publish(std::move(next));
        FinishRelease(child,nonce,receipt);
    }
    Json Recover(std::string const& child,std::string const& expectedIntent)
    {
        Effects.CheckParent();auto observed=Effects.Observe();Effects.CheckParent();
        auto next=State;
        if(next.RecoverObserved(child,expectedIntent,observed.is_null()))Publish(std::move(next));
        return observed;
    }
};

}
