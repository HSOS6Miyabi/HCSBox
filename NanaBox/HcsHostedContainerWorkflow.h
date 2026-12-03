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
public:
    ChildLifecycle(Dependencies& state,DependencyPersistence& disk,ChildEffects& effects)
        :State(state),Disk(disk),Effects(effects){}
    Json Create(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
        std::vector<std::string> const& resources,std::string const& receipt)
    {
        Effects.CheckParent();auto nonce=State.Attach(parent,child,epoch,resources);
        State.BindMountReceipt(child,nonce,receipt);Save();
        try
        {
            auto mounted=Effects.Mount(receipt);Effects.CheckParent();
            State.Complete(child,nonce,true,false,receipt);Save();
            nonce=State.Begin(child,epoch,parent,"Create");Save();
            auto result=Effects.Create(mounted);Effects.CheckParent();
            State.Complete(child,nonce,false,false,receipt);Save();return result;
        }
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
    }
    Json Control(ParentIdentity const& parent,std::string const& child,std::string const& epoch,std::string const& action)
    {
        if(action!="Start"&&action!="Stop"&&action!="Terminate")throw winrt::hresult_invalid_argument();
        Effects.CheckParent();auto receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto nonce=State.Begin(child,epoch,parent,action=="Terminate"?"Stop":action);Save();
        try
        {
            auto result=Effects.Control(action);Effects.CheckParent();bool absent=action!="Start";
            if(absent&&!Effects.Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if(absent){Effects.Release(receipt);Effects.CheckParent();}
            State.Complete(child,nonce,absent,absent,absent?"":receipt);Save();return result;
        }
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
    }
    void Delete(ParentIdentity const& parent,std::string const& child,std::string const& epoch)
    {
        Effects.CheckParent();auto receipt=State.Child(child).at("MountReceiptId").get<std::string>();
        auto nonce=State.Begin(child,epoch,parent,"Delete");Save();
        try
        {
            if(!Effects.Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            Effects.Release(receipt);Effects.CheckParent();
            State.Complete(child,nonce,true,true,"");Save();
        }
        catch(...){State.MarkUncertain(child,nonce);Save();throw;}
    }
    Json Recover(std::string const& child,std::string const& expectedIntent)
    {
        Effects.CheckParent();auto observed=Effects.Observe();
        State.RecoverObserved(child,expectedIntent,observed.is_null());Save();return observed;
    }
};

}
