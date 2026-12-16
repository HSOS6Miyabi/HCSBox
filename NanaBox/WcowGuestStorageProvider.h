// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestStorageSlots.h"
#include "WcowGuestStorageNativeIds.h"
#include "WcowGcsNativeQuery.h"

namespace NanaBox::WcowGuestStorage
{
// One composition for real HCS, optional Microsoft native layer IDs, protected
// sandbox/ACL ownership, exact parent slot reservations, and inbox GCS queries.
// Lifetime: store lock + ParentLease outlive this object and every returned
// Admission's use. Each later operation reopens these exact protected records.
class Provider
{
    HcsLayers::Store& Store;
    HostedSystems::ParentLease& Parent;
    NativeLayerIds Ids;
    ParentSlots Slots;
    WcowGcsCapability::NativeEffects Gcs;
    NativeBackend Native;
    ProtectedJournal Journal;
    Executor Run;
    void Check(Admission const& a)
    {
        if(!a.WindowsInboxGcs||a.Confidential||!a.Parent.Same(Parent.Get()))throw winrt::hresult_access_denied();
        Slots.Check(a);Ids.Check(Store,a);(void)WcowGcsCapability::Admit(Gcs);
    }
public:
    Provider(HcsLayers::Store& store,HostedSystems::ParentLease& parent,
        std::function<Json()> protectedCreationReader)
        :Store(store),Parent(parent),Slots(store,parent),Gcs(parent,std::move(protectedCreationReader)),
        Native(store,parent,[this](Admission const& a){Check(a);}),Journal(store),Run(Native,Journal){}
    // Worker creation-publication hook only, never a UI operation or adoption.
    void RegisterCreatedParent(Json const& exactCreationDocument)
    {Parent.Check();(void)WcowGcsCapability::Admit(Gcs);Slots.RegisterCreatedParent(exactCreationDocument);}
    // receipt must already be durably bound to the child dependency intent.
    // A worker crash during Reserve is then discoverable without its return.
    Admission PrepareWithReceipt(std::string const& sandboxId,std::vector<std::string> const& layerIds,
        std::string const& child,std::string const& epoch,std::string const& receipt)
    {
        Parent.Check();(void)Id(child);(void)Id(epoch);(void)Id(receipt);(void)WcowGcsCapability::Admit(Gcs);
        auto proof=WcowSandbox::ReadProof(Store,sandboxId);WcowSandbox::Pins pins(Store,proof);
        if(proof.Parents!=layerIds)throw winrt::hresult_access_denied();
        Admission a;a.Parent=Parent.Get();a.Child=child;a.Epoch=epoch;a.Receipt=receipt;
        a.ScratchId=proof.Id;a.ScratchPath=proof.Path;a.ScratchIdentity=proof.Identity;a.ScratchWitness=proof.Witness;
        a.GuestRoot="C:\\NanaBox\\Wcow\\"+a.Receipt;a.WindowsInboxGcs=true;a.Confidential=false;
        a.Layers=Ids.Prepare(Store,layerIds,a.Receipt);Slots.Reserve(a);return a;
    }
    Admission ReadAdmission(std::string const& receipt)
    {
        (void)Id(receipt);auto state=Journal.Read(receipt);auto const& i=state.at("Identity");
        Admission a;a.Parent=HostedSystems::ParentIdentity::ReadProtected(i.at("Parent"));
        a.Child=i.at("Child");a.Epoch=i.at("Epoch");a.Receipt=i.at("Receipt");a.ScratchId=i.at("ScratchId");
        a.ScratchPath=i.at("ScratchPath");a.ScratchIdentity=i.at("ScratchIdentity");a.ScratchWitness=i.at("ScratchWitness");
        a.GuestRoot=i.at("GuestRoot");a.Reservation=i.at("Reservation");a.Lun=i.at("Lun").get<unsigned>();
        a.WindowsInboxGcs=true;a.ExclusiveSlot=true;
        for(auto const& l:i.at("Layers"))a.Layers.push_back({l.at("Id"),l.at("NativeId"),l.at("HostPath"),l.at("ShareName"),l.at("Witness")});
        if(a.Receipt!=receipt||Identity(a)!=i)throw winrt::hresult_access_denied();
        (void)PureEffects(a);
        if(state.at("Phase")!="Released")Check(a);
        else {Parent.Check();if(!a.Parent.Same(Parent.Get()))throw winrt::hresult_access_denied();}
        return a;
    }
    HostedSystems::MountedStorage Mount(Admission const& a)
    {Run.Begin(Store,a);return Run.Mounted(a);}
    bool HasJournal(std::string const& receipt)
    {
        (void)Id(receipt);auto state=Journal.Read(receipt);
        if(state.is_null())return false;
        if(state.at("Version")!=1||state.at("Identity").at("Receipt")!=receipt)
            throw winrt::hresult_access_denied();
        return true;
    }
    // Cancel only the durable reservation/reference gap before Run.Begin.
    // Once any mapper journal exists this entry point refuses, including its
    // own interrupted cancellation; use ReadAdmission + RecoverMetadata then.
    void CancelUnsubmitted(std::string const& sandboxId,std::vector<std::string> const& layerIds,
        std::string const& child,std::string const& epoch,std::string const& receipt,
        std::function<void()> requireExactChildAbsent)
    {
        if(!requireExactChildAbsent)throw winrt::hresult_invalid_argument();
        requireExactChildAbsent();if(HasJournal(receipt))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto a=PrepareWithReceipt(sandboxId,layerIds,child,epoch,receipt);Native.RequireRevoked(a);
        auto proof=WcowSandbox::ReadProof(Store,sandboxId);WcowSandbox::Pins pins(Store,proof);
        auto sandbox=WcowSandbox::Read(Store,sandboxId);
        if(!sandbox.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        requireExactChildAbsent();
        Json pending={{"Version",1},{"Identity",Identity(a)},{"Phase","Dereferencing"},
            {"Applied",0},{"Pending",nullptr},{"References",true}};
        Journal.Cas(receipt,nullptr,pending);
        References(Store,a,false);auto released=pending;released["Phase"]="Released";released["References"]=false;
        Journal.Cas(receipt,pending,released);Slots.Release(a,Journal);
    }
    HostedSystems::MountedStorage ReadMounted(Admission const& a){return Run.Mounted(a);}
    // No implicit reconstruction from user JSON: admission comes from this
    // service or protected exact Identity record and is revalidated on each use.
    void ResumeAcknowledged(Admission const& a){Run.Map(Store,a);}
    void RecoverMetadata(Admission const& a){Run.RecoverMetadata(Store,a);}
    void Release(Admission const& a,std::function<void()> requireExactChildAbsent,
        SandboxDisposition disposition=SandboxDisposition::Release)
    {
        auto state=Journal.Read(a.Receipt);
        if(state.at("Identity")!=Identity(a))throw winrt::hresult_access_denied();
        if(state.at("Phase")=="Dereferencing")
        {
            if(!requireExactChildAbsent)throw winrt::hresult_invalid_argument();requireExactChildAbsent();
            if(state.at("Applied")!=0||!state.at("Pending").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            Run.RecoverMetadata(Store,a,disposition);
        }
        else if(state.at("Phase")!="Released")Run.Rollback(Store,a,std::move(requireExactChildAbsent),disposition);
        Slots.Release(a,Journal);
    }
};
}
