// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include "WcowScsiContract.h"
#include <cstdint>
#include <string>
#include <stdexcept>
#include <utility>

namespace NanaBox::WcowCreator
{
// Native-free production phase/CAS seam. Effects must hold the owned-store
// lock. Failure never commits the in-memory revision and has no retry path.
template<class Effects> nlohmann::json AdvanceAsset(nlohmann::json const& current,
    std::string const& phase,Effects&& effects)
{
    auto revision=current.at("Revision").get<std::uint64_t>();
    auto previous=current.value("Phase",std::string());
    bool valid=(!revision&&previous.empty()&&phase=="Reserved")||
        (revision==1&&previous=="Reserved"&&phase=="CopyIntent")||
        (revision==2&&previous=="CopyIntent"&&phase=="GrantAccessIntent")||
        (revision==3&&previous=="GrantAccessIntent"&&phase=="Ready");
    if(!valid)throw std::invalid_argument("Invalid utility-VM asset phase transition");
    auto next=current;next["Revision"]=revision+1;next["Phase"]=phase;
    effects(next,revision);return next;
}
// Native-free production document seam. Owned asset paths are supplied by
// Assets after successful witness-checked copy, never a user request.
inline nlohmann::json Document(std::string const& owner,std::string const& bootFiles,
    std::string const& scratch,std::uint64_t memory,std::uint32_t processors)
{
    using Json=nlohmann::json;
    if(owner.empty()||bootFiles.empty()||scratch.empty()||memory<128||memory>1048576||
        (memory&1)||!processors||processors>64)throw std::invalid_argument("Invalid utility-VM boot recipe");
    Json vm;
    vm["StopOnReset"]=true;
    vm["GuestConnection"]=Json::object();
    vm["Chipset"]["Uefi"]["BootThis"]={{"DevicePath","\\EFI\\Microsoft\\Boot\\bootmgfw.efi"},{"DeviceType","VmbFs"}};
    vm["ComputeTopology"]["Memory"]={{"SizeInMB",memory},{"AllowOvercommit",true},{"EnableHotHint",true}};
    vm["ComputeTopology"]["Processor"]={{"Count",processors}};
    auto& devices=vm["Devices"];
    devices["HvSocket"]["HvSocketConfig"]={{"DefaultBindSecurityDescriptor","D:P(A;;FA;;;SY)(A;;FA;;;BA)"}};
    Json options={{"ReadOnly",true},{"ShareRead",true},{"CacheIo",true},{"PseudoOplocks",true},{"TakeBackupPrivilege",true}};
    devices["VirtualSmb"]={{"DirectFileMappingInMB",1024},
        {"Shares",Json::array({{{"Name","os"},{"Path",bootFiles},{"Options",options}}})}};
    // hcsshim v0.12.9 guestrequest.ScsiControllerGuids[0]: controller index 0.
    devices["Scsi"][WcowScsi::Controller0]["Attachments"]["0"]={{"Path",scratch},{"Type","VirtualDisk"}};
    return {{"SchemaVersion",{{"Major",2},{"Minor",1}}},{"Owner",owner},
        {"ShouldTerminateOnLastHandleClosed",true},{"VirtualMachine",std::move(vm)}};
}
}
