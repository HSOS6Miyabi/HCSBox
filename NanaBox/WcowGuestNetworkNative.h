// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestNetworkExecutor.h"
#include "HcsHostedSystemParentLease.h"
#include "HcsLayerStore.h"

namespace NanaBox::WcowGuestNetworking
{
class NativeBackend final:public Backend
{
    HostedSystems::ParentLease& Parent;
    std::function<void(Admission const&,bool)> ReservationCheck;
public:
    NativeBackend(HostedSystems::ParentLease& parent,std::function<void(Admission const&,bool)> check)
        :Parent(parent),ReservationCheck(std::move(check))
    {if(!ReservationCheck)throw winrt::hresult_invalid_argument();}
    void Check(Admission const& a,bool mapping)override
    {
        Parent.Check();Require(a.Parent==Parent.Get().Describe(),"The exact owned parent process/runtime changed");ReservationCheck(a,mapping);Parent.Check();
    }
    void Modify(Json const& request)override
    {
        auto text=winrt::to_hstring(request.dump());HcsWorkflows::Operation operation;
        // GuestRequest is routed by HCS to the already negotiated inbox GCS.
        // No second guest connection, named pipe, or client capability is used.
        winrt::check_hresult(::HcsModifyComputeSystem(Parent.Handle(),operation.get(),text.c_str(),nullptr));
        operation.MarkSubmitted();HcsWorkflows::Document result;
        winrt::check_hresult(operation.Wait(30000,result));Parent.Check();
    }
};
class ProtectedJournal final:public Journal
{
    HcsLayers::Store& Store;
    std::filesystem::path Path(std::string const& receipt)const
    {Require(Guid(receipt)==receipt,"Invalid network receipt");return Store.RootPath()/(L"wcow-network."+std::wstring(winrt::to_hstring(receipt))+L".json");}
public:
    explicit ProtectedJournal(HcsLayers::Store& store):Store(store){}
    Json Read(std::string const& receipt)override
    {
        auto path=Path(receipt);if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        return Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
    }
    void Cas(std::string const& receipt,Json const& expected,Json const& next)override
    {
        Require(next.dump().size()<=4*1024*1024,"Network journal exceeds metadata bound");
        Require(Read(receipt)==expected,"Guest network journal changed after inspection");Store.WriteMetadata(Path(receipt),next);
        Require(Read(receipt)==next,"Guest network journal publication cannot be verified");
    }
};
class Reservations
{
    HcsLayers::Store& Store;
    std::filesystem::path Path()const{return Store.RootPath()/L"wcow-network-reservations.json";}
    Json Read()const
    {
        if(::GetFileAttributesW(Path().c_str())==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return {{"Version",1},{"Revision",0},{"Rows",Json::array()}};winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(Path(),4*1024*1024));
        Require(value.is_object()&&value.size()==3&&value.at("Version")==1&&value.at("Rows").is_array()&&value.at("Rows").size()<=64,"Invalid guest network reservations");
        (void)Number(value.at("Revision"));return value;
    }
    void Save(Json const& before,Json next)
    {
        Require(Read()==before,"Network reservations changed");auto revision=Number(before.at("Revision"));Require(revision<UINT64_MAX,"Network reservation revision exhausted");next["Revision"]=revision+1;
        Require(next.dump().size()<=4*1024*1024,"Network reservations exceed metadata bound");Store.WriteMetadata(Path(),next);Require(Read()==next,"Network reservation publication failed");
    }
public:
    explicit Reservations(HcsLayers::Store& store):Store(store){}
    Json Find(std::string const& receipt)const
    {auto value=Read();for(auto const& row:value.at("Rows"))if(row.at("Receipt")==receipt)return row;return nullptr;}
    void Reserve(Admission const& a,Json const& protectedParentCreation)
    {
        Validate(a);Require(protectedParentCreation.at("Parent")==a.Parent&&protectedParentCreation.at("ParentEpoch")==a.ParentEpoch,"Parent creation transaction changed");
        auto before=Read();Require(before.at("Rows").size()<64,"Guest network reservation table is full");std::set<std::string> ids;
        auto const& doc=protectedParentCreation.at("CreateDocument");
        if(doc.at("VirtualMachine").contains("Devices"))
        {
            auto const& devices=doc.at("VirtualMachine").at("Devices");
            if(devices.contains("NetworkAdapters"))
            {
                auto const& adapters=devices.at("NetworkAdapters");Require(adapters.is_object(),"Parent creation network adapter inventory is unavailable");
                for(auto const& adapter:adapters.items())
                {
                    ids.emplace(Guid(adapter.key()));
                    if(adapter.value().contains("EndpointId"))for(auto const& nic:a.Nics)
                        Require(Guid(adapter.value().at("EndpointId"))!=Guid(nic.Endpoint.at("ID")),"Parent creation document already assigns this endpoint to another adapter");
                }
            }
        }
        for(auto const& row:before.at("Rows"))
        {
            Require(row.at("Receipt")!=a.Receipt,"Receipt already reserved; read its exact admission instead of reserving again");auto const& other=row.at("Identity");
            if(other.at("Parent").at("ManagedId")==a.Parent.at("ManagedId"))
            {
                Require(other.at("Parent")==a.Parent,"An older parent runtime still has a retained guest network reservation");
                Require(other.at("GuestNamespaceId")!=a.GuestNamespaceId,"This parent already maps the selected namespace");
                for(auto const& nic:other.at("Nics"))ids.emplace(Guid(nic.at("AdapterId")));
            }
        }
        for(auto const& nic:a.Nics)Require(ids.emplace(nic.AdapterId).second,"Allocated network adapter ID collides with a protected parent device/reservation");
        auto next=before;next["Rows"].push_back({{"Receipt",a.Receipt},{"Identity",Identity(a)}});Save(before,next);
    }
    void Check(Admission const& a)const
    {auto row=Find(a.Receipt);Require(!row.is_null()&&row.at("Identity")==Identity(a),"Network reservation belongs to another exact admission");}
    void Release(Admission const& a,Json const& state)
    {
        Require(state.at("Identity")==Identity(a)&&state.at("Phase")=="Released"&&state.at("Pending").is_null(),"Guest network effects are not durably removed");
        auto before=Read();auto next=before;auto& rows=next["Rows"];bool removed=false;
        rows.erase(std::remove_if(rows.begin(),rows.end(),[&](Json const& row)
        {if(row.at("Receipt")!=a.Receipt)return false;Require(row.at("Identity")==Identity(a),"Network reservation ownership changed");removed=true;return true;}),rows.end());
        if(removed)Save(before,next);
    }
};
}
