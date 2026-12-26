// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedContainerWorkflow.h"
#include "HcsContainerCredentialGuard.h"
#include "HcsHostedCcgSocket.h"
#include "WcowGuestStorageProvider.h"
#include "WcowGuestNetworkProvider.h"
#include "HostedDeviceForwardingProvider.h"
#include "HostedDeviceToolShare.h"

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
    std::unique_ptr<HostedDeviceToolShare::Provider> DeviceTools;
    std::unique_ptr<HostedDeviceForwarding::Provider> Devices;
    bool RetainRegistration=false;
    std::function<void(Json const&)> NativeCreated;
    WcowGuestStorage::Admission ReadStagedAdmission(std::string const& receipt)
    {
        if(!Storage.HasJournal(receipt))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING),L"The retained guest mount was not acknowledged.");
        auto admission=Storage.ReadAdmission(receipt);
        if(!admission.Parent.Same(Parent.Get())||admission.Receipt!=receipt||
            Json(admission.Child)!=Item.at("Id")||Json(admission.Epoch)!=Item.at("Epoch")||
            admission.ScratchId!=Configuration.SandboxId||admission.Layers.size()!=Configuration.LayerIds.size())
            throw winrt::hresult_access_denied();
        for(size_t i=0;i<admission.Layers.size();++i)
            if(admission.Layers[i].ManagedId!=Configuration.LayerIds[i])throw winrt::hresult_access_denied();
        return admission;
    }
public:
    NativeChildEffects(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& configuration,Json const& item,
        Json const& prepared,ParentLease& parent,WcowGuestStorage::Provider& storage,Native& api,bool credentialed,
        std::function<Json()> creationReader,std::function<void(ParentLease&)> beforeCreate={},bool retainRegistration=false,
        std::function<void(Json const&)> nativeCreated={})
        :Store(store),Configuration(configuration),Item(item),Prepared(prepared),Parent(parent),Storage(storage),Api(api),Credentialed(credentialed),BeforeCreate(std::move(beforeCreate)),RetainRegistration(retainRegistration),NativeCreated(std::move(nativeCreated))
    {
        if(Configuration.Options.Network)Networking=std::make_unique<WcowGuestNetworking::Provider>(Store,Parent,creationReader);
        if(!Configuration.Options.Extras.Devices.empty())
        {
            // This resource provider implements explicit DDA/VPCI forwarding.
            // A host class selector or GPU mirror must not be relabeled as DDA.
            for(auto const& device:Configuration.Options.Extras.Devices)
                if(device.Kind!=ContainerExtras::DeviceKind::DeviceInstance)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Hosted class sharing and GPU mirror require their own verified guest providers. Select an explicit prepared PCI device for VPCI forwarding.");
            DeviceTools=std::make_unique<HostedDeviceToolShare::Provider>(Store,Parent,creationReader);
            Devices=std::make_unique<HostedDeviceForwarding::Provider>(Store,Parent,*DeviceTools,creationReader);
        }
    }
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
        std::optional<Json> forwarding;
        if(Devices)
        {
            // Prepare returns only after the shipped probe's protected readonly
            // VSMB mapping has a positive native acknowledgement. Its receipt
            // is discoverable by mount receipt even if forwarding never starts.
            auto tool=DeviceTools->Prepare(Item.at("Id"),Item.at("Epoch"),mounted.MountReceiptId);
            auto selections=ContainerExtras::Describe(Configuration.Options.Extras).at("AssignedDevices");
            auto minor=VirtualPciHostSchemaMinor(NativeVirtualPciHostOperations().QueryHcsBasic());
            auto admission=Devices->PrepareWithReceipt(selections,Item.at("Id"),Item.at("Epoch"),mounted.MountReceiptId,tool.Receipt,tool.GuestPath,minor);
            forwarding=Devices->Map(admission);
        }
        // Both ordinary and CCG native creation consume the same substituted
        // guest locations. Neither branch submits host selector text to GCS.
        ContainerCCG::PrivateJson privateDocument(Document(Prepared,Configuration,Parent.Get(),mounted,Item.at("Id"),Item.at("Epoch"),network,forwarding));
        return Credentialed?Api.CreateCredentialed(Item,privateDocument.Value,NativeCreated):Api.Create(Item,privateDocument.Value,NativeCreated);
    }
    Json Observe()override{return Api.Observe(Item,Item.at("RuntimeId")!="");}
    Json Control(std::string const& action)override{return Api.Control(Item,action);}
    void RequireStagedMount(std::string const& receipt)override
    {
        auto admission=ReadStagedAdmission(receipt);
        (void)Storage.ReadMounted(admission); // requires acknowledged Mounted, no pending native step
    }
    void ReleaseStagedMount(std::string const& receipt)override
    {
        auto absent=[&](){if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));};
        absent();
        auto admission=ReadStagedAdmission(receipt);
        Storage.Release(admission,absent,WcowGuestStorage::SandboxDisposition::KeepRegistration);
        absent();
        // Dereferencing returns the sandbox directly to the registration.
        // A resumed Released receipt must agree with that retained owner.
        auto sandbox=WcowSandbox::Read(Store,Configuration.SandboxId);
        if(sandbox.at("References")!=Json::array({Item.at("Id")})||!sandbox.at("Grant").is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    void Release(std::string const& receipt)override
    {
        if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto absent=[&](){if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));};
        // Forwarding was prepared after networking. Remove its guest-visible
        // VPCI nodes, then its readonly tool share, before releasing older maps.
        if(Devices&&Devices->HasReceipt(receipt))
        {auto device=Devices->ReadAdmission(receipt);Devices->Release(device,absent);}
        else if(DeviceTools&&DeviceTools->HasReceipt(receipt))
            DeviceTools->CancelUnsubmitted(Item.at("Id"),Item.at("Epoch"),receipt,absent);
        if(Networking&&Networking->HasReceipt(receipt))
        {
            auto network=Networking->ReadAdmission(receipt);
            Networking->Release(network,[&](){if(!Observe().is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));});
        }
        // The CCG socket precedes networking/device preparation in Create.
        HostedCcg::ReleaseForChild(Store,Parent,Item);
        if(Storage.HasJournal(receipt))
        {auto admission=Storage.ReadAdmission(receipt);Storage.Release(admission,absent);}
        else Storage.CancelUnsubmitted(Configuration.SandboxId,Configuration.LayerIds,Item.at("Id"),Item.at("Epoch"),receipt,absent);
        if(RetainRegistration)WcowSandbox::Reference(Store,WcowSandbox::ReadProof(Store,Configuration.SandboxId),Item.at("Id"),true);
    }
};
}
