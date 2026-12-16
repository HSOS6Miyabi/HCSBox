// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestStoragePlan.h"
#include "HcsHostedSystemParentLease.h"
#include "HcsLayerStore.h"
#include "WcowSandbox.h"
#include "WcowParentMutationGuard.h"

namespace NanaBox::WcowGuestStorage
{
// All effects have a durable pending intent. Any exception, failed result or
// process death leaves that intent unresolved; neither replay nor inverse is
// safe without independent native/guest evidence.
struct Backend
{
    virtual ~Backend()=default;
    virtual void Check(Admission const&)=0;
    virtual void Grant(Admission const&)=0;
    virtual void RequireGrant(Admission const&)=0;
    virtual void Revoke(Admission const&,std::function<void()> const& requireDetached)=0;
    virtual void RequireRevoked(Admission const&)=0;
    virtual void Modify(Json const&)=0;
};
class NativeBackend final:public Backend
{
    HostedSystems::ParentLease& Parent;
    HcsLayers::Store& Store;
    std::function<void(Admission const&)> CheckReservation;
public:
    // CheckReservation validates a protected parent configuration + exclusive
    // live controller-0 reservation, scratch ACL grant, native layer IDs and
    // private guest mount namespace. No UI-provided capability flags suffice.
    NativeBackend(HcsLayers::Store& store,HostedSystems::ParentLease& parent,std::function<void(Admission const&)> check)
        :Parent(parent),Store(store),CheckReservation(std::move(check))
    {if(!CheckReservation)throw winrt::hresult_invalid_argument();}
    void Check(Admission const& a)override
    {Parent.Check();if(!Parent.Get().Same(a.Parent))throw winrt::hresult_access_denied();CheckReservation(a);}
    void Grant(Admission const& a)override
    {
        Check(a);auto proof=WcowSandbox::ReadProof(Store,a.ScratchId);
        if(WcowSandbox::Read(Store,a.ScratchId).at("Grant").is_null())WcowSandbox::GrantVmAccess(Store,proof,Parent,a.Receipt);
        else WcowSandbox::RequireGrant(Store,proof,a.Parent,a.Receipt);
    }
    void RequireGrant(Admission const& a)override
    {Check(a);WcowSandbox::RequireGrant(Store,WcowSandbox::ReadProof(Store,a.ScratchId),a.Parent,a.Receipt);}
    void Revoke(Admission const& a,std::function<void()> const& requireDetached)override
    {
        Check(a);requireDetached();
        if(!WcowSandbox::Read(Store,a.ScratchId).at("Grant").is_null())
            WcowSandbox::RevokeVmAccess(Store,WcowSandbox::ReadProof(Store,a.ScratchId),Parent,a.Receipt,requireDetached);
    }
    void RequireRevoked(Admission const& a)override
    {Check(a);if(!WcowSandbox::Read(Store,a.ScratchId).at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));}
    void Modify(Json const& request)override
    {
        WcowParentPublication::NativeMutationGate gate(Parent.Get().Instance.at("RuntimeId").get<std::string>());
        auto text=winrt::to_hstring(request.dump());HcsWorkflows::Operation operation;
        winrt::check_hresult(::HcsModifyComputeSystem(Parent.Handle(),operation.get(),text.c_str(),nullptr));
        operation.MarkSubmitted();HcsWorkflows::Document result;
        winrt::check_hresult(operation.Wait(30000,result));Parent.Check();
    }
};
struct Journal
{
    virtual ~Journal()=default;
    virtual Json Read(std::string const& receipt)=0;
    virtual void Cas(std::string const& receipt,Json const& expected,Json const& next)=0;
};
// Store's exclusive catalog.lock must remain held through the full execution.
class ProtectedJournal final:public Journal
{
    HcsLayers::Store& Store;
    std::filesystem::path Path(std::string const& receipt)
    {(void)Id(receipt);return Store.RootPath()/(L"wcow-storage."+std::wstring(winrt::to_hstring(receipt))+L".json");}
public:
    explicit ProtectedJournal(HcsLayers::Store& store):Store(store){}
    Json Read(std::string const& receipt)override
    {
        auto path=Path(receipt);
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,1024*1024));
        if(!value.is_object()||value.at("Version")!=1||!value.at("Identity").is_object()||
            value.at("Identity").at("Receipt")!=receipt)throw winrt::hresult_access_denied();
        return value;
    }
    void Cas(std::string const& receipt,Json const& expected,Json const& next)override
    {
        if(Read(receipt)!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Store.WriteMetadata(Path(receipt),next);
        if(Read(receipt)!=next)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
// Pins and catalog references cover the complete mapping lifetime. References
// deliberately remain after this object dies and after an uncertain call.
class OwnedPins
{
    std::vector<winrt::handle> Pins;
    std::unique_ptr<WcowSandbox::Pins> Sandbox;
public:
    OwnedPins(HcsLayers::Store& store,Admission const& a)
    {
        auto catalog=store.Read().Snapshot();
        auto require=[&](std::string const& id,char const* kind)
        {
            for(auto const& row:catalog.at("Layers"))if(row.at("Id")==id)
            {
                if(row.at("Phase")!="Ready"||row.at("Kind")!=kind)throw winrt::hresult_access_denied();
                return;
            }
            throw winrt::hresult_access_denied();
        };
        for(auto const& l:a.Layers)
        {
            require(l.ManagedId,"ReadOnly");
            if(l.Witness!=store.ReadWitness(l.ManagedId)||l.HostPath!=winrt::to_string(store.LayerPath(l.ManagedId).wstring()))
                throw winrt::hresult_access_denied();
            Pins.push_back(store.PinOwnedDirectory(l.Witness));
        }
        auto proof=WcowSandbox::ReadProof(store,a.ScratchId);std::vector<std::string> parents;
        for(auto const& l:a.Layers)parents.push_back(l.ManagedId);
        if(proof.Path!=a.ScratchPath||proof.Identity!=a.ScratchIdentity||proof.Witness!=a.ScratchWitness||proof.Parents!=parents)
            throw winrt::hresult_access_denied();
        Sandbox=std::make_unique<WcowSandbox::Pins>(store,proof);
    }
};
enum class SandboxDisposition { Release, KeepRegistration };
inline void References(HcsLayers::Store& store,Admission const& a,bool acquire,
    SandboxDisposition disposition=SandboxDisposition::Release)
{
    if(acquire&&disposition!=SandboxDisposition::Release)throw winrt::hresult_invalid_argument();
    auto catalog=store.Read();auto change=[&](std::string const& id)
    {catalog.Reference(id,a.Receipt,acquire,HcsLayers::Unsigned(catalog.Snapshot().at("Revision")));};
    for(auto const& l:a.Layers)change(l.ManagedId);
    auto proof=WcowSandbox::ReadProof(store,a.ScratchId);
    if(proof.Path!=a.ScratchPath||proof.Identity!=a.ScratchIdentity||proof.Witness!=a.ScratchWitness)
        throw winrt::hresult_access_denied();
    if(disposition==SandboxDisposition::KeepRegistration)
    {
        WcowSandbox::ReturnToRegistration(store,proof,a.Receipt,a.Child);
        store.Publish(catalog);
    }
    else
    {
        store.Publish(catalog);
        WcowSandbox::Reference(store,proof,a.Receipt,acquire);
    }
}
class Executor
{
    Backend& Native;Journal& Log;
    void Save(Admission const& a,Json& state,Json next)
    {Log.Cas(a.Receipt,state,next);state=std::move(next);}
public:
    Executor(Backend& native,Journal& log):Native(native),Log(log){}
    // Reference() is idempotent; these are the only two interrupted metadata
    // transitions that can be resumed without replaying any native operation.
    void RecoverMetadata(HcsLayers::Store& store,Admission const& a,
        SandboxDisposition disposition=SandboxDisposition::Release)
    {
        (void)PureEffects(a);OwnedPins pins(store,a);auto state=Log.Read(a.Receipt);
        if(state.at("Identity")!=Identity(a)||!state.at("Pending").is_null())throw winrt::hresult_access_denied();
        auto phase=state.at("Phase").get<std::string>();auto next=state;
        if(disposition==SandboxDisposition::KeepRegistration&&phase!="Dereferencing")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        if(phase=="Referencing")
        {Native.Check(a);References(store,a,true);next["Phase"]="Granting";}
        else if(phase=="Granting")
        {Native.Grant(a);next["Phase"]="Mapping";}
        else if(phase=="Revoking"&&state.at("Applied")==0)
        {Native.RequireRevoked(a);next["Phase"]="Dereferencing";}
        else if(phase=="Dereferencing"&&state.at("Applied")==0)
        {Native.Check(a);References(store,a,false,disposition);next["References"]=false;next["Phase"]="Released";}
        else throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        Save(a,state,next);
    }
    void Begin(HcsLayers::Store& store,Admission const& a)
    {
        (void)PureEffects(a);OwnedPins pins(store,a);Native.Check(a);
        Json state=nullptr;Json next={{"Version",1},{"Identity",Identity(a)},{"Phase","Referencing"},
            {"Applied",0},{"Pending",nullptr},{"References",true}};
        Save(a,state,next);References(store,a,true);next=state;next["Phase"]="Granting";Save(a,state,next);
        Native.Grant(a);next=state;next["Phase"]="Mapping";Save(a,state,next);
        Map(store,a);
    }
    // Resume is allowed only between acknowledged effects, never Pending.
    void Map(HcsLayers::Store& store,Admission const& a)
    {
        auto effects=PureEffects(a);OwnedPins pins(store,a);auto state=Log.Read(a.Receipt);
        if(state.at("Identity")!=Identity(a)||state.at("Phase")!="Mapping"||!state.at("Pending").is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto done=state.at("Applied").get<size_t>();if(done>effects.size())throw winrt::hresult_invalid_argument();
        for(size_t i=done;i<effects.size();++i)
        {
            Native.RequireGrant(a);auto next=state;next["Pending"]={{"Direction","Add"},{"Index",i},{"Kind",effects[i].Kind}};
            Save(a,state,next);Native.Modify(effects[i].Add);Native.Check(a);
            next=state;next["Pending"]=nullptr;next["Applied"]=i+1;Save(a,state,next);
        }
        auto next=state;next["Phase"]="Mounted";Save(a,state,next);
    }
    HostedSystems::MountedStorage Mounted(Admission const& a)
    {
        auto effects=PureEffects(a);auto state=Log.Read(a.Receipt);Native.RequireGrant(a);
        if(state.at("Identity")!=Identity(a)||state.at("Phase")!="Mounted"||!state.at("Pending").is_null()||
            state.at("Applied")!=effects.size())throw winrt::hresult_access_denied();
        HostedSystems::MountedStorage result;result.Parent=a.Parent;result.ContainerId=a.Child;result.ContainerEpoch=a.Epoch;
        result.SandboxId=a.ScratchId;result.GuestRoot=a.GuestRoot;result.MountReceiptId=a.Receipt;
        for(auto const& l:a.Layers)result.Layers.push_back({l.ManagedId,l.NativeId,
            "\\\\?\\VMSMB\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\"+l.ShareName});
        return result;
    }
    // Caller must prove the exact child is absent before invoking rollback.
    // Guest uncombine -> guest unmount -> host detach -> shares, strict reverse.
    void Rollback(HcsLayers::Store& store,Admission const& a,std::function<void()> requireChildAbsent,
        SandboxDisposition disposition=SandboxDisposition::Release)
    {
        if(!requireChildAbsent)throw winrt::hresult_invalid_argument();requireChildAbsent();
        auto effects=PureEffects(a);OwnedPins pins(store,a);auto state=Log.Read(a.Receipt);
        if(state.at("Identity")!=Identity(a)||!state.at("Pending").is_null()||
            (state.at("Phase")!="Mounted"&&state.at("Phase")!="Mapping"&&state.at("Phase")!="Removing"&&state.at("Phase")!="Revoking"&&
                state.at("Phase")!="Referencing"&&state.at("Phase")!="Granting"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto count=state.at("Applied").get<size_t>();if(count>effects.size())throw winrt::hresult_invalid_argument();
        if((state.at("Phase")=="Referencing"||state.at("Phase")=="Granting")&&count!=0)throw winrt::hresult_invalid_argument();
        while(count)
        {
            Native.RequireGrant(a);requireChildAbsent();auto next=state;next["Phase"]="Removing";
            next["Pending"]={{"Direction","Remove"},{"Index",count-1},{"Kind",effects[count-1].Kind}};
            Save(a,state,next);Native.Modify(effects[count-1].Remove);Native.Check(a);
            next=state;next["Pending"]=nullptr;next["Applied"]=--count;Save(a,state,next);
        }
        // Persist cleanup intent first; crash here retains refs until recovery.
        auto next=state;next["Phase"]="Revoking";Save(a,state,next);
        Native.Revoke(a,[&](){requireChildAbsent();if(state.at("Applied")!=0||!state.at("Pending").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));});
        next=state;next["Phase"]="Dereferencing";Save(a,state,next);References(store,a,false,disposition);
        next=state;next["References"]=false;next["Phase"]="Released";Save(a,state,next);
    }
};
}
