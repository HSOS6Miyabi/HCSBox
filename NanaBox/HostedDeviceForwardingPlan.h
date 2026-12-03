// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestNetworkPlan.h"
#include "VirtualPciConfiguration.h"

namespace NanaBox::HostedDeviceForwarding
{
using Json=nlohmann::json;
using WcowGuestNetworking::Require;
using WcowGuestNetworking::Guid;
using WcowGuestNetworking::Text;
using WcowGuestNetworking::Number;
// The host selector and guest identity are distinct. Only a service-side
// protected selection resolves a host LocationPath to a PnP instance + VF.
// This provider is DDA/VPCI. GPU mirror and class-wide sharing are separate.
struct Device
{
    Json Selection;
    std::string HostInstance,Slot;
    std::uint16_t Function=0;
};
struct Admission
{
    Json Parent;
    std::string Receipt,Child,Epoch,ToolReceipt,ToolGuestPath;
    std::uint32_t SchemaMinor=3;
    std::vector<Device> Devices;
};
inline Json Identity(Admission const& a)
{
    WcowGuestNetworking::ParentIdentity(a.Parent);
    for(auto const& id:{a.Receipt,a.Child,a.Epoch,a.ToolReceipt})Require(Guid(id)==id,"Noncanonical forwarding identity");
    Text(a.ToolGuestPath,32768);Require(a.SchemaMinor>=3&&a.SchemaMinor<=65535,"VPCI requires negotiated schema 2.3+");
    Require(!a.Devices.empty()&&a.Devices.size()<=32,"Expected 1-32 forwarding devices");
    Json rows=Json::array();std::set<std::string> slots,functions,selections;
    for(auto const& d:a.Devices)
    {
        Require(d.Selection.is_object()&&d.Selection.size()==2&&d.Selection.at("Type")=="DeviceInstance","Only explicit instance selections have a forwarding contract");
        Text(d.Selection.at("LocationPath"),4096);Text(d.HostInstance,4096);
        Require(d.HostInstance.find('\\')!=std::string::npos&&d.HostInstance.rfind("\\\\?\\",0)!=0,"Expected host PnP instance identity");
        Require(Guid(d.Slot)==d.Slot&&slots.emplace(d.Slot).second,"Invalid or duplicate VPCI slot");
        Require(functions.emplace(VirtualPciFold(d.HostInstance)+":"+std::to_string(d.Function)).second,"Duplicate host function");
        Require(selections.emplace(VirtualPciFold(d.Selection.dump())).second,"Duplicate original selection");
        rows.push_back({{"Selection",d.Selection},{"HostInstance",d.HostInstance},{"Function",d.Function},{"Slot",d.Slot}});
    }
    return {{"Parent",a.Parent},{"Receipt",a.Receipt},{"Child",a.Child},{"Epoch",a.Epoch},
        {"ToolReceipt",a.ToolReceipt},{"ToolGuestPath",a.ToolGuestPath},{"SchemaMinor",a.SchemaMinor},{"Devices",rows}};
}
inline Admission ReadProtectedAdmission(Json const& j)
{
    Admission a;a.Parent=j.at("Parent");a.Receipt=j.at("Receipt");a.Child=j.at("Child");a.Epoch=j.at("Epoch");a.ToolReceipt=j.at("ToolReceipt");a.ToolGuestPath=j.at("ToolGuestPath");
    a.SchemaMinor=static_cast<std::uint32_t>(Number(j.at("SchemaMinor"),65535));Require(j.at("Devices").is_array()&&j.at("Devices").size()<=32,"Invalid forwarding devices");
    for(auto const& d:j.at("Devices")){Device item;item.Selection=d.at("Selection");item.HostInstance=d.at("HostInstance");item.Slot=d.at("Slot");item.Function=static_cast<std::uint16_t>(Number(d.at("Function"),65535));a.Devices.push_back(item);}
    Require(Identity(a)==j,"Unexpected forwarding identity fields");return a;
}
inline VirtualPciConfiguration Configuration(Admission const& a)
{
    (void)Identity(a);VirtualPciConfiguration c;c.Configured=true;
    for(auto const& d:a.Devices){VirtualPciDeviceConfiguration v;VirtualPciFunctionConfiguration f;f.DeviceInstancePath=d.HostInstance;f.VirtualFunction=d.Function;v.Functions.push_back(f);c.Devices.emplace(d.Slot,v);}return c;
}
inline Json Add(Device const& d)
{
    VirtualPciDeviceConfiguration v;VirtualPciFunctionConfiguration f;f.DeviceInstancePath=d.HostInstance;f.VirtualFunction=d.Function;v.Functions.push_back(f);
    return {{"ResourcePath","VirtualMachine/Devices/VirtualPci/"+d.Slot},{"RequestType","Add"},{"Settings",MakeHcsVirtualPciDevice(v)}};
}
inline Json Remove(Device const& d)
{return {{"ResourcePath","VirtualMachine/Devices/VirtualPci/"+d.Slot},{"RequestType","Remove"}};}
inline std::string BusInstance(Device const& d)
{return "VMBUS\\{44c4f61d-4444-4400-9d52-802e27ede19f}\\{"+d.Slot+"}";}
inline Json GuestAssignments(Json const& probe,Device const& d)
{
    Require(probe.is_object()&&probe.size()==3&&probe.at("Version")==1&&probe.at("ParentInstanceId")==BusInstance(d),"Probe returned another VMBus identity");
    auto const& paths=probe.at("LocationPaths");Require(paths.is_array()&&!paths.empty()&&paths.size()<=64,"Guest device did not expose bounded location paths");
    Json out=Json::array();std::set<std::string> seen;
    for(auto const& p:paths){Text(p,4096);auto s=p.get<std::string>();Require(s.find_first_of("\r\n") == s.npos&&seen.emplace(VirtualPciFold(s)).second,"Duplicate/control guest location path");out.push_back({{"Type","DeviceInstance"},{"LocationPath",p}});}return out;
}
struct Journal
{
    virtual ~Journal()=default;
    virtual Json Read(std::string const&)=0;
    virtual void Cas(std::string const&,Json const&,Json const&)=0;
};
struct Backend
{
    virtual ~Backend()=default;
    virtual void Check(Admission const&)=0;
    // Acquires durable parent slot, host-function and tool-share references.
    // Idempotent only for the exact receipt identity, never a client assertion.
    virtual void Reserve(Admission const&)=0;
    virtual void Admit(Admission const&,Device const&)=0;
    virtual void Modify(Json const&)=0;
    // Return only after the exact helper is terminal, its streams are fully
    // drained and its owned process session is released. Any exception leaves
    // its process lifetime uncertain and must retain all forwarding resources.
    virtual Json Probe(Admission const&,Device const&)=0;
    virtual void Release(Admission const&,Json const&)=0;
};
class Executor
{
    Backend& Native;Journal& Log;
    void Save(Admission const& a,Json& state,Json next){Log.Cas(a.Receipt,state,next);state=std::move(next);}
    Json State(Admission const& a)
    {auto s=Log.Read(a.Receipt);Require(s.at("Identity")==Identity(a)&&s.at("Pending").is_null(),"Forwarding state is foreign or uncertain");Require(Number(s.at("Applied"),a.Devices.size())==s.at("Guest").size(),"Invalid forwarding progress");return s;}
public:
    Executor(Backend& native,Journal& log):Native(native),Log(log){}
    void Begin(Admission const& a)
    {
        auto id=Identity(a);Native.Check(a);Json s=nullptr;
        Save(a,s,{{"Version",1},{"Identity",id},{"Phase","Reserving"},{"Applied",0},{"Pending",nullptr},{"Guest",Json::array()}});
        Resume(a);
    }
    void Resume(Admission const& a)
    {
        auto s=State(a);Native.Check(a);
        if(s.at("Phase")=="Reserving"){Native.Reserve(a);auto n=s;n["Phase"]="Mapping";Save(a,s,n);}
        Require(s.at("Phase")=="Mapping","Receipt cannot resume mapping");
        // One native Add and one read-only guest probe per device. Persist Add
        // intent before dispatch; neither timeout nor exception permits replay.
        for(auto i=Number(s.at("Applied"),a.Devices.size());i<a.Devices.size();++i)
        {
            Native.Check(a);Native.Admit(a,a.Devices[i]);auto n=s;n["Pending"]={{"Kind","VPCIAdd"},{"Index",i}};Save(a,s,n);
            Native.Modify(Add(a.Devices[i]));Native.Check(a);
            // Add is acknowledged but probe may fail/crash: retain slot and
            // function, never detach as though Add had not happened.
            n=s;n["Pending"]={{"Kind","GuestProbe"},{"Index",i}};Save(a,s,n);
            auto guest=GuestAssignments(Native.Probe(a,a.Devices[i]),a.Devices[i]);Native.Check(a);
            n=s;n["Guest"].push_back(guest);n["Applied"]=i+1;n["Pending"]=nullptr;Save(a,s,n);
        }
        auto n=s;n["Phase"]="Ready";Save(a,s,n);
    }
    // A readonly command still owns an executable image and may remain alive
    // after launch/stream/timeout failures. This journal has no independently
    // durable exact-helper terminal/release proof, so neither another probe
    // nor cleanup can consume this pending intent, including after restart.
    void RecoverProbe(Admission const& a)
    {
        auto s=Log.Read(a.Receipt);Require(s.at("Identity")==Identity(a)&&s.at("Phase")=="Mapping"&&s.at("Pending").at("Kind")=="GuestProbe","No pending guest probe");
        throw std::runtime_error("The exact previous helper process has no durable terminal/release proof; retain GuestProbe pending and its tool share without retry or cleanup");
    }
    Json Receipt(Admission const& a)
    {
        auto s=State(a);Native.Check(a);Require(s.at("Phase")=="Ready"&&s.at("Applied")==a.Devices.size(),"Forwarding is not ready");
        Json devices=Json::array();std::set<std::string> seen;
        for(auto const& group:s.at("Guest"))for(auto const& d:group){Require(seen.emplace(VirtualPciFold(d.at("LocationPath").get<std::string>())).second,"Guest identity collision");devices.push_back(d);}
        return {{"Kind","WcowVPCIAndGuestLocationPathsAcknowledged"},{"Identity",Identity(a)},{"AssignedDevices",devices}};
    }
    void Rollback(Admission const& a,std::function<void()> const& requireChildAbsent)
    {
        Require(static_cast<bool>(requireChildAbsent),"Exact child absence proof is required");auto s=Log.Read(a.Receipt);
        Require(s.at("Identity")==Identity(a),"Foreign forwarding receipt");requireChildAbsent();
        // Child absence says nothing about a helper executing in the parent
        // UVM. State() rejects every Pending value, including GuestProbe, before
        // any VPCI Remove or tool-reference release can occur.
        s=State(a);
        // Releasing can resume after the tool share itself has been removed.
        // Native.Release validates its own exact idempotent resource receipts.
        if(s.at("Phase")!="Releasing")Native.Check(a);
        Require(s.at("Phase")=="Ready"||s.at("Phase")=="Mapping"||s.at("Phase")=="Removing"||s.at("Phase")=="Reserving"||s.at("Phase")=="Releasing","Cannot clean up this forwarding receipt");
        while(Number(s.at("Applied"),a.Devices.size()))
        {
            auto i=Number(s.at("Applied"))-1;Native.Check(a);requireChildAbsent();auto n=s;n["Phase"]="Removing";n["Pending"]={{"Kind","VPCIRemove"},{"Index",i}};Save(a,s,n);
            Native.Modify(Remove(a.Devices[i]));Native.Check(a);n=s;n["Pending"]=nullptr;n["Applied"]=i;n["Guest"].erase(n["Guest"].end()-1);Save(a,s,n);
        }
        auto n=s;n["Phase"]="Releasing";Save(a,s,n);requireChildAbsent();Native.Release(a,s);n=s;n["Phase"]="Released";Save(a,s,n);
    }
};
}
