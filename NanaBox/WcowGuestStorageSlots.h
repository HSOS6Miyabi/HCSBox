// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestStorageExecutor.h"

namespace NanaBox::WcowGuestStorage
{
// This is an owned configuration ledger, not a fabricated HCS Configuration
// property query. Register is invoked by the worker only after successful parent
// creation from the exact document. Every later SCSI mutator must use this ledger
// and the ParentLease gate. Existing VMs with untracked modifications cannot be
// enrolled. The schema offers no public live attachment enumeration property.
class ParentSlots
{
    HcsLayers::Store& Store;
    HostedSystems::ParentLease& Parent;
    static Json Claim(Admission const& a)
    {auto value=Identity(a);value.erase("Lun");value.erase("Reservation");return value;}
    std::filesystem::path Path()const
    {
        auto runtime=Id(Parent.Get().Instance.at("RuntimeId"));
        return Store.RootPath()/(L"wcow-slots."+std::wstring(winrt::to_hstring(Parent.Get().ManagedId))+L"."+
            std::wstring(winrt::to_hstring(runtime))+L".json");
    }
    Json Read()const
    {
        Parent.Check();auto path=Path();
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,1024*1024));
        if(value.at("Version")!=1||value.at("Parent")!=Parent.Get().Describe()||
            !value.at("Reservations").is_array()||!value.at("Attachments").is_object()||
            value.at("Attachments")!=WcowScsi::InitialAttachments(value.at("CreationDocument").at("VirtualMachine").at("Devices").at("Scsi")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return value;
    }
    void Cas(Json const& before,Json const& after)
    {
        Parent.Check();if(Read()!=before)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Store.WriteMetadata(Path(),after);if(Read()!=after)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
public:
    ParentSlots(HcsLayers::Store& store,HostedSystems::ParentLease& parent):Store(store),Parent(parent){}
    // Only a freshly created, service-owned exact parent is eligible. This must
    // be part of its creation journal publication, before exposing mutator APIs.
    void RegisterCreatedParent(Json const& exactCreationDocument)
    {
        Parent.Check();auto before=Read();if(!before.is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        auto const& vm=exactCreationDocument.at("VirtualMachine");
        if(exactCreationDocument.at("Owner")!=Parent.Get().NativeOwner||!vm.contains("GuestConnection")||
            !vm.at("Devices").contains("VirtualSmb"))throw winrt::hresult_invalid_argument();
        auto attachments=WcowScsi::InitialAttachments(vm.at("Devices").at("Scsi"));
        Json after={{"Version",1},{"Parent",Parent.Get().Describe()},{"CreationDocument",exactCreationDocument},
            {"Attachments",attachments},{"Reservations",Json::array()}};Cas(before,after);
    }
    void Reserve(Admission& a)
    {
        Parent.Check();if(!a.Parent.Same(Parent.Get()))throw winrt::hresult_access_denied();
        for(auto const& id:{a.Child,a.Epoch,a.Receipt})(void)Id(id);
        auto before=Read();if(before.is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"The exact parent has no complete owned SCSI configuration ledger.");
        std::set<unsigned> used;
        for(auto const& entry:before.at("Attachments").items())used.insert(static_cast<unsigned>(std::stoul(entry.key())));
        for(auto const& r:before.at("Reservations"))
        {
            used.insert(r.at("Lun").get<unsigned>());
            if(r.at("Receipt")==a.Receipt)
            {
                if(r.at("Child")!=a.Child||r.at("Epoch")!=a.Epoch||r.at("StorageClaim")!=Claim(a))throw winrt::hresult_access_denied();
                a.Lun=r.at("Lun").get<unsigned>();a.Reservation=r.at("Id");a.ExclusiveSlot=true;
                Check(a);return;
            }
        }
        unsigned lun=0;for(;lun<64&&used.count(lun);++lun){}
        if(lun==64)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES));
        auto reservation=HcsNamespaceIdentity::NewKernelId();auto after=before;
        after["Reservations"].push_back({{"Id",reservation},{"Receipt",a.Receipt},{"Child",a.Child},{"Epoch",a.Epoch},{"Lun",lun},{"StorageClaim",Claim(a)}});
        Cas(before,after);a.Lun=lun;a.Reservation=reservation;a.ExclusiveSlot=true;
    }
    void Check(Admission const& a)const
    {
        if(!a.Parent.Same(Parent.Get())||!a.ExclusiveSlot)throw winrt::hresult_access_denied();
        auto value=Read();if(value.is_null()||value.at("Attachments").contains(std::to_string(a.Lun)))throw winrt::hresult_access_denied();
        unsigned matches=0;
        for(auto const& r:value.at("Reservations"))if(r.at("Lun")==a.Lun)
        {
            if(r.at("Id")!=a.Reservation||r.at("Receipt")!=a.Receipt||r.at("Child")!=a.Child||r.at("Epoch")!=a.Epoch||r.at("StorageClaim")!=Claim(a))
                throw winrt::hresult_access_denied();++matches;
        }
        if(matches!=1)throw winrt::hresult_access_denied();
    }
    void Release(Admission const& a,Journal& journal)
    {
        auto state=journal.Read(a.Receipt);
        if(state.at("Identity")!=Identity(a)||state.at("Phase")!="Released"||state.at("References")!=false||
            state.at("Applied")!=0||!state.at("Pending").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        auto before=Read();if(before.is_null())throw winrt::hresult_access_denied();
        bool present=false;for(auto const& r:before.at("Reservations"))if(r.at("Id")==a.Reservation)present=true;
        if(!present)return;Check(a);auto after=before;auto& rows=after["Reservations"];
        rows.erase(std::remove_if(rows.begin(),rows.end(),[&](Json const& r){return r.at("Id")==a.Reservation;}),rows.end());
        Cas(before,after);
    }
};
}
