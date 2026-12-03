// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedContainerWorkflow.h"
#include "HcsContainerCredentialGuard.h"
#include "HcsHostedCcgSocket.h"
#include "WcowGuestStorageProvider.h"
#include "WcowGuestNetworkProvider.h"

namespace NanaBox::HostedSystems
{
// Native is the existing HcsContainers::Native owner/epoch checked adapter.
// The credentialed flag is supplied only by the guarded CCG service path.
template<class Native> class NativeChildEffects final:public ChildEffects
{
    HcsLayers::Store& Store;
    HcsContainers::HcsContainerConfiguration const& Configuration;
    Json const& Item;Json const& Prepared;
    ParentLease& Parent;WcowGuestStorage::Provider& Storage;Native& Api;bool Credentialed;
    std::function<void(ParentLease&)> BeforeCreate;
    std::unique_ptr<WcowGuestNetworking::Provider> Networking;
    bool RetainRegistration=false;
    std::function<void(Json const&)> NativeCreated;
public:
    NativeChildEffects(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& configuration,Json const& item,
        Json const& prepared,ParentLease& parent,WcowGuestStorage::Provider& storage,Native& api,bool credentialed,
        std::function<Json()> creationReader,std::function<void(ParentLease&)> beforeCreate={},bool retainRegistration=false,
        std::function<void(Json const&)> nativeCreated={})
        :Store(store),Configuration(configuration),Item(item),Prepared(prepared),Parent(parent),Storage(storage),Api(api),Credentialed(credentialed),BeforeCreate(std::move(beforeCreate)),RetainRegistration(retainRegistration),NativeCreated(std::move(nativeCreated))
    {if(Configuration.Options.Network)Networking=std::make_unique<WcowGuestNetworking::Provider>(Store,Parent,std::move(creationReader));}
    void CheckParent()override{Parent.Check();}
    MountedStorage Mount(std::string const& receipt)override
    {
        auto proof=WcowSandbox::ReadProof(Store,Configuration.SandboxId);
        auto row=WcowSandbox::Read(Store,Configuration.SandboxId);
        WcowSandbox::Pins pins(Store,proof);
        if(row.at("References").empty())WcowSandbox::Reference(Store,proof,receipt,true);
        else if(row.at("References").size()==1&&row.at("References").at(0)==Item.at("Id"))
        {
            if(!row.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            auto next=row;next["References"]=Json::array({receipt});
            WcowSandbox::Cas(Store,proof.Id,row,next);
        }
        else if(row.at("References").size()!=1||row.at("References").at(0)!=receipt)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto admission=Storage.PrepareWithReceipt(Configuration.SandboxId,Configuration.LayerIds,
            Item.at("Id"),Item.at("Epoch"),receipt);return Storage.Mount(admission);
    }
    Json Create(MountedStorage const& mounted)override
    {
        if(BeforeCreate){Parent.Check();BeforeCreate(Parent);Parent.Check();}
        std::optional<GuestNetworkMapping> network;
        if(Networking)
        {
            auto admission=Networking->PrepareWithReceipt(Item.at("Id"),Item.at("Epoch"),*Configuration.Options.Network,mounted.MountReceiptId);
            network=Networking->Map(admission);
        }
        ContainerCCG::PrivateJson privateDocument(Document(Prepared,Configuration,Parent.Get(),mounted,Item.at("Id"),Item.at("Epoch"),network));
        return Credentialed?Api.CreateCredentialed(Item,privateDocument.Value,NativeCreated):Api.Create(Item,privateDocument.Value,NativeCreated);
    }
    Json Observe()override{return Api.Observe(Item,Item.at("RuntimeId")!="");}
    Json Control(std::string const& action)override{return Api.Control(Item,action);}
    void Release(std::string const& receipt)override
    {
        if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        HostedCcg::ReleaseForChild(Store,Parent,Item);
        if(Networking&&Networking->HasReceipt(receipt))
        {
            auto network=Networking->ReadAdmission(receipt);
            Networking->Release(network,[&](){if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));});
        }
        auto absent=[&](){if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));};
        if(Storage.HasJournal(receipt))
        {auto admission=Storage.ReadAdmission(receipt);Storage.Release(admission,absent);}
        else Storage.CancelUnsubmitted(Configuration.SandboxId,Configuration.LayerIds,Item.at("Id"),Item.at("Epoch"),receipt,absent);
        if(RetainRegistration)WcowSandbox::Reference(Store,WcowSandbox::ReadProof(Store,Configuration.SandboxId),Item.at("Id"),true);
    }
};
}
