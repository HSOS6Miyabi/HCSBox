// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemModel.h"
#include "WcowScsiContract.h"

namespace NanaBox::WcowGuestStorage
{
using Json=nlohmann::json;
using HostedSystems::ParentIdentity;
using HcsContainers::Id;
struct Layer { std::string ManagedId,NativeId,HostPath,ShareName; Json Witness; };
// Service-created admission, never parsed from a client request. The parent
// allocator must reserve controller 0/LUN under the same exclusive parent gate.
struct Admission
{
    ParentIdentity Parent;
    std::string Child,Epoch,Receipt,ScratchId,ScratchPath,ScratchIdentity,GuestRoot,Reservation;
    Json ScratchWitness;
    unsigned Lun=0;
    bool WindowsInboxGcs=false,Confidential=false,ExclusiveSlot=false;
    std::vector<Layer> Layers;
};
struct Effect {std::string Kind; Json Add,Remove;};
inline Json Guest(std::string const& type,std::string const& action,Json const& settings)
{return {{"GuestRequest",{{"ResourceType",type},{"RequestType",action},{"Settings",settings}}}};}
inline std::vector<Effect> PureEffects(Admission const& a)
{
    a.Parent.Validate();
    for(auto const& id:{a.Child,a.Epoch,a.Receipt,a.ScratchId,a.Reservation})(void)Id(id);
    if(!a.WindowsInboxGcs||a.Confidential||!a.ExclusiveSlot||a.Lun>=64||a.Layers.empty()||a.Layers.size()>128)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"WCIFS requires a Windows inbox-GCS parent and an exclusively reserved controller-0 slot.");
    auto text=[](std::string const& p){if(p.empty()||p.size()>32768||p.find('\0')!=p.npos)throw winrt::hresult_invalid_argument();};
    text(a.ScratchPath);text(a.ScratchIdentity);text(a.GuestRoot);
    // Guest mount paths are service-generated under a private fixed namespace.
    if(a.GuestRoot!="C:\\NanaBox\\Wcow\\"+a.Receipt)throw winrt::hresult_access_denied();
    std::set<std::string> ids,names;std::vector<Effect> result;Json layers=Json::array();
    for(auto const& l:a.Layers)
    {
        (void)Id(l.ManagedId);(void)Id(l.NativeId);text(l.HostPath);
        if(l.ShareName!="nb"+a.Receipt+"-"+std::to_string(result.size())||
            !ids.emplace(l.ManagedId).second||!names.emplace(l.ShareName).second)throw winrt::hresult_invalid_argument();
        Json options={{"ReadOnly",true},{"ShareRead",true},{"CacheIo",true},{"PseudoOplocks",true},
            {"TakeBackupPrivilege",true},{"NoDirectmap",true}};
        auto path="VirtualMachine/Devices/VirtualSmb/Shares";
        result.push_back({"Share",{{"ResourcePath",path},{"RequestType","Add"},{"Settings",{{"Name",l.ShareName},{"Path",l.HostPath},{"Options",options}}}},
            {{"ResourcePath",path},{"RequestType","Remove"},{"Settings",{{"Name",l.ShareName}}}}});
        layers.push_back({{"Id",l.NativeId},{"Path","\\\\?\\VMSMB\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\"+l.ShareName}});
    }
    auto slot=std::string("VirtualMachine/Devices/Scsi/")+WcowScsi::Controller0+"/Attachments/"+std::to_string(a.Lun);
    result.push_back({"ScratchAttachment",{{"ResourcePath",slot},{"RequestType","Add"},
        {"Settings",{{"Path",a.ScratchPath},{"Type","VirtualDisk"},{"ReadOnly",false}}}},{{"ResourcePath",slot},{"RequestType","Remove"}}});
    Json mount={{"ContainerPath",a.GuestRoot},{"Lun",a.Lun}};
    result.push_back({"ScratchGuestMount",Guest("MappedVirtualDisk","Add",mount),Guest("MappedVirtualDisk","Remove",mount)});
    // WCIFS is the inbox default; sending FilterType breaks pre-2.9 strict GCS.
    result.push_back({"CombinedLayers",Guest("CombinedLayers","Add",{{"ContainerRootPath",a.GuestRoot},{"Layers",layers}}),
        Guest("CombinedLayers","Remove",{{"ContainerRootPath",a.GuestRoot}})});
    return result;
}
inline Json Identity(Admission const& a)
{
    Json layers=Json::array();for(auto const& l:a.Layers)layers.push_back({{"Id",l.ManagedId},{"NativeId",l.NativeId},
        {"HostPath",l.HostPath},{"ShareName",l.ShareName},{"Witness",l.Witness}});
    return {{"Parent",a.Parent.Describe()},{"Child",a.Child},{"Epoch",a.Epoch},{"Receipt",a.Receipt},
        {"ScratchId",a.ScratchId},{"ScratchPath",a.ScratchPath},{"ScratchIdentity",a.ScratchIdentity},
        {"ScratchWitness",a.ScratchWitness},{"GuestRoot",a.GuestRoot},{"Reservation",a.Reservation},{"Lun",a.Lun},{"Layers",layers}};
}
}
