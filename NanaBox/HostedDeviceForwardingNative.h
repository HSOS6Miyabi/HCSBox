// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostedDeviceForwardingPlan.h"
#include "DeviceLocationIdentity.h"
#include "HcsHostedSystemParentLease.h"
#include "HcsOwnedProcessManager.h"
#include "VirtualPciNative.h"
#include "WcowParentMutationGuard.h"
#include "WcowGcsNativeQuery.h"

namespace NanaBox::HostedDeviceForwarding
{
// Caller retains Store's catalog lock and ParentLease for every operation.
class ProtectedJournal final:public Journal
{
    HcsLayers::Store& Store;
    std::filesystem::path Path(std::string const& id)const
    {Require(Guid(id)==id,"Invalid forwarding receipt");return Store.RootPath()/(L"wcow-device."+std::wstring(winrt::to_hstring(id))+L".json");}
public:
    explicit ProtectedJournal(HcsLayers::Store& store):Store(store){}
    Json Read(std::string const& id)override
    {
        auto p=Path(id);if(::GetFileAttributesW(p.c_str())==INVALID_FILE_ATTRIBUTES){auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
        auto j=Json::parse(RuntimeStorage::ReadProtectedText(p,4*1024*1024));Require(j.is_object()&&j.size()==6&&j.at("Version")==1&&j.at("Identity").at("Receipt")==id,"Invalid forwarding journal");return j;
    }
    void Cas(std::string const& id,Json const& before,Json const& after)override
    {Require(after.dump().size()<=4*1024*1024&&Read(id)==before,"Forwarding journal CAS mismatch");Store.WriteMetadata(Path(id),after);Require(Read(id)==after,"Forwarding journal publication failed");}
};
// Tool share must be a protected readonly VSMB mapping of the shipped probe,
// pinned by its existing resource provider. These methods cannot accept UI proof.
struct ToolReference
{
    virtual ~ToolReference()=default;
    virtual void Check(Admission const&)=0;
    virtual void Acquire(Admission const&)=0;
    virtual void Release(Admission const&)=0;
};
class Reservations
{
    HcsLayers::Store& Store;
    std::filesystem::path Path()const{return Store.RootPath()/L"wcow-device-reservations.json";}
    Json Read()const
    {
        if(::GetFileAttributesW(Path().c_str())==INVALID_FILE_ATTRIBUTES){auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return {{"Version",1},{"Revision",0},{"Rows",Json::array()}};winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
        auto j=Json::parse(RuntimeStorage::ReadProtectedText(Path(),4*1024*1024));Require(j.is_object()&&j.size()==3&&j.at("Version")==1&&j.at("Rows").is_array()&&j.at("Rows").size()<=1024,"Invalid forwarding reservations");(void)Number(j.at("Revision"));return j;
    }
    void Save(Json const& before,Json next)
    {Require(Read()==before,"Forwarding reservations changed");auto revision=Number(before.at("Revision"));Require(revision<UINT64_MAX,"Forwarding revision exhausted");next["Revision"]=revision+1;Require(next.dump().size()<=4*1024*1024,"Forwarding reservation table full");Store.WriteMetadata(Path(),next);Require(Read()==next,"Forwarding reservation publication failed");}
public:
    explicit Reservations(HcsLayers::Store& s):Store(s){}
    void Reserve(Admission const& a,Json const& protectedParentCreation)
    {
        auto identity=Identity(a);Require(protectedParentCreation.at("Parent")==a.Parent,"Parent creation evidence changed");auto before=Read();
        for(auto const& row:before.at("Rows"))if(row.at("Receipt")==a.Receipt){Require(row.at("Identity")==identity,"Receipt identity changed");return;}
        Require(before.at("Rows").size()<1024,"Forwarding reservation table full");
        auto const& devices=protectedParentCreation.at("CreateDocument").at("VirtualMachine").at("Devices");
        // Slots/functions in the immutable creation document remain occupied.
        auto occupied=devices.value("VirtualPci",Json::object());Require(occupied.is_object(),"Invalid parent VPCI inventory");
        for(auto const& item:occupied.items())for(auto const& d:a.Devices)
        {
            Require(VirtualPciFold(item.key())!=VirtualPciFold(d.Slot),"VPCI slot belongs to parent creation");
            for(auto const& f:item.value().at("Functions"))Require(VirtualPciFold(f.at("DeviceInstancePath"))!=VirtualPciFold(d.HostInstance)||f.at("VirtualFunction")!=d.Function,"Host function belongs to parent creation");
        }
        for(auto const& row:before.at("Rows"))for(auto const& old:row.at("Identity").at("Devices"))for(auto const& d:a.Devices)
        {
            Require(VirtualPciFold(old.at("HostInstance"))!=VirtualPciFold(d.HostInstance)||old.at("Function")!=d.Function,"Host function is retained by another receipt");
            if(row.at("Identity").at("Parent").at("ManagedId")==a.Parent.at("ManagedId"))
            {Require(row.at("Identity").at("Parent")==a.Parent,"Previous parent runtime still holds device reservations");Require(old.at("Slot")!=d.Slot,"Parent VPCI slot is reserved");}
        }
        auto next=before;next["Rows"].push_back({{"Receipt",a.Receipt},{"Identity",identity}});Save(before,next);
    }
    void Check(Admission const& a)const
    {auto all=Read();for(auto const& r:all.at("Rows"))if(r.at("Receipt")==a.Receipt){Require(r.at("Identity")==Identity(a),"Reservation identity mismatch");return;}throw std::runtime_error("Missing forwarding reservation");}
    void Release(Admission const& a)
    {auto before=Read(),next=before;auto& rows=next["Rows"];for(auto it=rows.begin();it!=rows.end();++it)if(it->at("Receipt")==a.Receipt){Require(it->at("Identity")==Identity(a),"Cannot release foreign reservation");rows.erase(it);Save(before,next);return;}}
};
class NativeBackend final:public Backend
{
    HostedSystems::ParentLease& Parent;Reservations& Slots;ToolReference& Tool;
    std::function<Json()> ParentCreation;
    WcowGcsCapability::NativeEffects Gcs;
    HcsWorkflows::OwnedProcessManager Processes;
    std::set<std::string> Admitted;
    static std::string Nonce(){GUID g{};winrt::check_hresult(::CoCreateGuid(&g));wchar_t s[40]{};::StringFromGUID2(g,s,40);return Guid(winrt::to_string(s));}
public:
    NativeBackend(HostedSystems::ParentLease& parent,Reservations& slots,ToolReference& tool,std::function<Json()> parentCreation)
        :Parent(parent),Slots(slots),Tool(tool),ParentCreation(std::move(parentCreation)),
        Gcs(parent,ParentCreation),Processes(parent.Get().KernelId,parent.Get().Instance.at("RuntimeId"),parent.Get().NamespaceId)
    {Require(static_cast<bool>(ParentCreation),"Missing protected parent creation reader");}
    void Check(Admission const& a)override
    {Parent.Check();Require(Parent.Get().Describe()==a.Parent,"Exact parent changed");(void)Identity(a);(void)WcowGcsCapability::Admit(Gcs);Tool.Check(a);Parent.Check();}
    void Reserve(Admission const& a)override
    {Check(a);Slots.Reserve(a,ParentCreation());Tool.Acquire(a);Tool.Check(a);}
    void Admit(Admission const& a,Device const& d)override
    {
        Check(a);Slots.Check(a);
        // Prove the user-selected host location is the same exact PnP instance.
        auto node=DeviceLocation::Locate(std::wstring(winrt::to_hstring(d.HostInstance)),true);bool match=false;
        for(auto const& path:DeviceLocation::Paths(node))if(VirtualPciFold(winrt::to_string(path))==VirtualPciFold(d.Selection.at("LocationPath")))match=true;
        Require(match,"Selected host location no longer resolves to the admitted PnP device");
        VirtualPciConfiguration c;c.Configured=true;VirtualPciDeviceConfiguration v;VirtualPciFunctionConfiguration f;f.DeviceInstancePath=d.HostInstance;f.VirtualFunction=d.Function;v.Functions.push_back(f);c.Devices.emplace(d.Slot,v);
        VirtualPciPreparedDevices prepared(c,a.SchemaMinor);prepared.Verify(c);Parent.Check();Admitted.emplace(d.Slot);
    }
    void Modify(Json const& request)override
    {
        WcowParentPublication::NativeMutationGate gate(Parent.Get().Instance.at("RuntimeId"));Parent.Check();
        if(request.at("RequestType")=="Add")
        {auto slot=request.at("ResourcePath").get<std::string>();slot=slot.substr(slot.rfind('/')+1);Require(Admitted.erase(slot)==1,"VPCI Add was not admitted");}
        auto text=winrt::to_hstring(request.dump());HcsWorkflows::Operation operation;
        winrt::check_hresult(::HcsModifyComputeSystem(Parent.Handle(),operation.get(),text.c_str(),nullptr));operation.MarkSubmitted();HcsWorkflows::Document result;winrt::check_hresult(operation.Wait(30000,result));Parent.Check();
    }
    Json Probe(Admission const& a,Device const& d)override
    {
        Check(a);Slots.Check(a);HcsWorkflows::ProcessRequest request;request.Action=HcsWorkflows::ProcessAction::Launch;request.RuntimeId=a.Parent.at("Instance").at("RuntimeId");request.RequestId=Nonce();
        request.Launch.Application=a.ToolGuestPath;request.Launch.Arguments={BusInstance(d)};request.Launch.Console=false;
        auto launched=Processes.Execute(request);auto session=launched.at("Session").at("SessionId").get<std::string>();
        request.Action=HcsWorkflows::ProcessAction::Read;request.Session=session;std::string output;auto deadline=::GetTickCount64()+30000;
        while(::GetTickCount64()<deadline)
        {
            Check(a);auto read=Processes.Execute(request);auto const& state=read.at("Session");
            if(!state.at("Starting").get<bool>())winrt::check_hresult(state.at("CreationStatus").get<HRESULT>());
            if(state.at("Created").get<bool>())winrt::check_hresult(state.at("StreamStatus").get<HRESULT>());
            auto const& streams=read.at("Streams");auto const& out=streams.at("Stdout");auto const& err=streams.at("Stderr");
            Require(!out.value("Gap",false)&&!err.value("Gap",false)&&out.value("Error",0)==0&&err.value("Error",0)==0,"Guest probe stream incomplete");
            auto encoded=out.at("DataBase64").get<std::string>();if(!encoded.empty())output+=HcsWorkflows::DecodeProcessBytes(encoded);Require(output.size()<=32768&&err.value("TotalBytes",0)==0,"Guest probe output exceeded bound or returned stderr");
            request.StdoutOffset=Number(out.at("NextOffset"));request.StderrOffset=Number(err.at("NextOffset"));
            if(state.at("Exited").get<bool>()&&out.at("Eof")==true&&err.at("Eof")==true&&Number(out.value("TotalBytes",Json(0)))==request.StdoutOffset)
            {
                Require(state.at("Exit").at("ExitCode")==0,"Guest device probe failed");request.Action=HcsWorkflows::ProcessAction::Release;
                auto released=Processes.Execute(request);auto const& settled=released.at("Session");
                Require(released.at("RuntimeId")==request.RuntimeId&&settled.at("SessionId")==session&&
                    settled.at("Exited")==true&&settled.at("Released")==true&&!settled.at("Starting").get<bool>()&&
                    !settled.at("ControlPending").get<bool>(),"Exact guest helper session was not terminal and released");
                Check(a);auto result=Json::parse(output);(void)GuestAssignments(result,d);return result;
            }
            ::Sleep(20);
        }
        // Readonly does not imply process quiescence. The helper may still be
        // starting/running or have unknown streams. Keep GuestProbe pending,
        // its VPCI/function/slot references and executable tool share. Neither
        // recovery nor rollback may retry the query or remove those resources.
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    void Release(Admission const& a,Json const& state)override
    {Parent.Check();Require(Parent.Get().Describe()==a.Parent,"Exact parent changed");Require(state.at("Identity")==Identity(a)&&state.at("Applied")==0&&state.at("Pending").is_null()&&state.at("Phase")=="Releasing","Native effects still retained");Tool.Release(a);Slots.Release(a);}
};
}
