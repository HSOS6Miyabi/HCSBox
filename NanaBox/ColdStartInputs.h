// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ColdStartInputHandles.h"
#include "ColdStartAclReceiptStore.h"
#include <Mile.Json.h>

namespace NanaBox::DelegatedColdStart
{
class ColdStartInputs
{
    using Json=nlohmann::json;
    std::unique_ptr<ProtectedColdStartAclJournal> Authority;
    InputHandles Handles;
    std::wstring WorkingDir;
    std::vector<Reference> Expected;
    std::map<std::pair<std::string,std::uint32_t>,std::wstring> EmptyOptical;
    std::vector<std::vector<Link>> Chains;
    std::wstring Resolve(std::string const& path)const
    {return ResolveInput(winrt::to_hstring(path).c_str(),WorkingDir);}
    Reference const& Item(ReferenceRole role)const
    {
        auto i=std::find_if(Expected.begin(),Expected.end(),[&](auto const& x){return x.Role==role;});
        if(i==Expected.end())throw winrt::hresult_access_denied();
        return *i;
    }
    bool Have(ReferenceRole role)const
    {return std::any_of(Expected.begin(),Expected.end(),[&](auto const& x){return x.Role==role;});}
    void CheckPath(Reference const& expected,Json const& actual)const
    {
        // HCS gets an independently rendered absolute path, not the model's
        // possibly relative input or an unrelated caller-provided document.
        auto out=std::wstring(winrt::to_hstring(actual.get<std::string>()).c_str());
        RequireReference(PlainDrivePath(out)&&SamePath(expected.Path,out));
    }
    static std::uint32_t Lun(std::string const& value)
    {
        RequireReference(!value.empty()&&value.size()<=2&&(value.size()==1||value.front()!='0'));
        unsigned result=0;for(auto c:value){RequireReference(c>='0'&&c<='9');result=result*10+static_cast<unsigned>(c-'0');}
        RequireReference(result<64);return result;
    }
public:
    ColdStartInputs(VirtualMachineConfiguration configuration,std::wstring const& workingDirectory,
        std::wstring const& protectedSnapshot):
        WorkingDir(workingDirectory)
    {
        // Known file-backed VM recipe only. Nothing that can add hidden host
        // paths/devices may reach the scanner's allowlisted typed evidence.
        if(!configuration.HcsIdentity.HasKernelId()||configuration.WcowUtilityVm.Configured||
            !configuration.SaveStateFile.empty()||!configuration.AdditionalHcsSettings.empty()||
            configuration.VirtualPMem.Configured||!configuration.VirtualPci.Devices.empty()||
            !configuration.Plan9Shares.empty()||!configuration.VirtualSmbShares.empty()||
            configuration.GuestFilesystemAccess.Enabled||configuration.Gpu.EnableHostDriverStore||
            configuration.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled||configuration.MirroredNetworking||
            !configuration.VirtioSerialPorts.empty()||configuration.ComPorts.UefiConsole!=UefiConsoleMode::Disabled||
            !configuration.ComPorts.ComPort1.empty()||!configuration.ComPorts.ComPort2.empty()||
            (configuration.HasCheckpointSettings&&configuration.CheckpointSettings.Enabled&&configuration.CheckpointSettings.Automatic))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"This VM has a host resource outside the delegated cold-start storage contract.");
        if(workingDirectory.size()<4||!PlainDrivePath(workingDirectory))
            throw winrt::hresult_access_denied();
        NormalizeScsiTopology(configuration);
        RequireReference(configuration.ScsiDevices.size()<=MaxDisks);
        auto add=[&](ReferenceRole role,std::string const& p,std::string controller={},std::uint32_t lun=0)
        {Expected.push_back({role,Resolve(p),std::move(controller),lun});};
        auto kernel=configuration.HcsIdentity.KernelName(configuration.Name);
        // Persistent state is pre-provisioned by an administrator. Initial
        // cold-start proof is read-only; never implicitly create a state file
        // in an absent path or adopt an object that appeared after inspection.
        add(ReferenceRole::Vmgs,configuration.GuestStateFile.empty()?kernel+".vmgs":configuration.GuestStateFile);
        add(ReferenceRole::Vmrs,configuration.RuntimeStateFile.empty()?kernel+".vmrs":configuration.RuntimeStateFile);
        if(configuration.LinuxKernelDirect)
        {
            auto const& boot=*configuration.LinuxKernelDirect;
            RequireReference(configuration.GuestType==GuestType::Linux&&Fs::path(winrt::to_hstring(boot.KernelFilePath).c_str()).is_absolute());
            add(ReferenceRole::Kernel,boot.KernelFilePath);
            if(!boot.InitRdPath.empty())
            {
                RequireReference(Fs::path(winrt::to_hstring(boot.InitRdPath).c_str()).is_absolute());
                add(ReferenceRole::Initrd,boot.InitRdPath);
            }
        }
        for(auto const& disk:configuration.ScsiDevices)
        {
            if(disk.Type==ScsiDeviceType::VirtualDisk)add(ReferenceRole::Disk,disk.Path,disk.ControllerId,disk.Location);
            else if(disk.Type==ScsiDeviceType::VirtualImage)
            {
                if(disk.Path.empty())EmptyOptical.emplace(std::pair{disk.ControllerId,disk.Location},L"");
                else add(ReferenceRole::Optical,disk.Path,disk.ControllerId,disk.Location);
            }
            else throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        }
        Authority=std::make_unique<ProtectedColdStartAclJournal>(Fs::path(protectedSnapshot),configuration.HcsIdentity);
        Handles.BindAuthority(Authority->Get(),Expected);
        Identities used;
        for(auto const& item:Expected)
        {
            if(item.Role==ReferenceRole::Disk)
            {
                auto chain=WalkChain(Handles,item.Path);
                for(std::size_t i=0;i<chain.size();++i)
                    used.Add(chain[i].Identity,i==0?ReferenceRole::Disk:ReferenceRole::Parent);
                Chains.push_back(std::move(chain));
            }
            else used.Add(Handles.Pin(item.Path,item.Role,false).value(),item.Role);
        }
        Handles.Verify();
    }

    // The production boot does not perform a second path resolution from the
    // settings UI. Each privilege-changing file action consumes this exact
    // pinned path once. Out-of-order/repeated/other-role grants fail closed.
    template<class GrantCall>
    void GrantState(ReferenceRole role,std::wstring const& current,GrantCall const& grant)
    {
        RequireReference(role==ReferenceRole::Vmgs||role==ReferenceRole::Vmrs);
        auto const& file=Item(role);
        RequireReference(SamePath(file.Path,current));Handles.Grant(file.Path,role,grant);
    }
    template<class GrantCall>
    void GrantScsi(ScsiDeviceConfiguration const& device,GrantCall const& grant)
    {
        auto const slot=std::pair{device.ControllerId,device.Location};
        if(device.Type==ScsiDeviceType::VirtualImage&&device.Path.empty())
        {RequireReference(EmptyOptical.count(slot)!=0);return;}
        auto i=std::find_if(Expected.begin(),Expected.end(),[&](auto const& ref)
        {return (ref.Role==ReferenceRole::Disk||ref.Role==ReferenceRole::Optical)&&
            ref.Controller==slot.first&&ref.Lun==slot.second;});
        RequireReference(i!=Expected.end()&&
            (i->Role==ReferenceRole::Disk?device.Type==ScsiDeviceType::VirtualDisk:device.Type==ScsiDeviceType::VirtualImage)&&
            SamePath(i->Path,Resolve(device.Path)));
        Handles.Grant(i->Path,i->Role,grant);
    }

    void VerifyNativeDocument(Json const& document)
    {
        auto const& vm=document.at("VirtualMachine");
        RequireReference(vm.is_object());
        for(auto const& field:vm.items())
            RequireReference(field.key()=="Chipset"||field.key()=="ComputeTopology"||field.key()=="StorageQoS"||
                field.key()=="Devices"||field.key()=="SecuritySettings"||field.key()=="GuestState"||
                field.key()=="GuestConnection"||field.key()=="Services");
        auto const& state=vm.at("GuestState");RequireReference(state.is_object()&&state.size()==2);
        CheckPath(Item(ReferenceRole::Vmgs),state.at("GuestStateFilePath"));
        CheckPath(Item(ReferenceRole::Vmrs),state.at("RuntimeStateFilePath"));
        auto const& chipset=vm.at("Chipset");
        RequireReference(chipset.is_object());
        for(auto const& field:chipset.items())
            RequireReference(field.key()=="Uefi"||field.key()=="LinuxKernelDirect"||field.key()=="BaseBoardSerialNumber"||
                field.key()=="ChassisSerialNumber"||field.key()=="ChassisAssetTag"||field.key()=="SystemInformation");
        RequireReference(chipset.contains("LinuxKernelDirect")==Have(ReferenceRole::Kernel));
        if(Have(ReferenceRole::Kernel))
        {
            auto const& boot=chipset.at("LinuxKernelDirect");
            for(auto const& field:boot.items())
                RequireReference(field.key()=="KernelFilePath"||field.key()=="InitRdPath"||field.key()=="KernelCmdLine");
            CheckPath(Item(ReferenceRole::Kernel),boot.at("KernelFilePath"));
            RequireReference(boot.contains("InitRdPath")==Have(ReferenceRole::Initrd));
            if(Have(ReferenceRole::Initrd))CheckPath(Item(ReferenceRole::Initrd),boot.at("InitRdPath"));
        }
        auto const& devices=vm.at("Devices");
        for(auto const& d:devices.items())
            RequireReference(d.key()=="Scsi"||d.key()=="NetworkAdapters"||d.key()=="ComPorts"||
                d.key()=="VideoMonitor"||d.key()=="EnhancedModeVideo"||d.key()=="Keyboard"||d.key()=="Mouse"||d.key()=="Battery");
        auto scsi=devices.value("Scsi",Json::object());RequireReference(scsi.is_object());
        std::set<std::pair<std::string,std::uint32_t>> seen;
        for(auto const& controller:scsi.items())
        {
            RequireReference(controller.value().is_object()&&controller.value().size()==1);
            auto const& attachments=controller.value().at("Attachments");RequireReference(attachments.is_object());
            for(auto const& attachment:attachments.items())
            {
                auto slot=std::pair{controller.key(),Lun(attachment.key())};
                auto const& value=attachment.value();
                RequireReference(seen.emplace(slot).second&&value.is_object()&&value.size()==2);
                if(EmptyOptical.count(slot))
                {RequireReference(value.at("Type")=="Iso"&&value.at("Path")=="");continue;}
                auto i=std::find_if(Expected.begin(),Expected.end(),[&](auto const& ref)
                {return (ref.Role==ReferenceRole::Disk||ref.Role==ReferenceRole::Optical)&&
                    ref.Controller==slot.first&&ref.Lun==slot.second;});
                RequireReference(i!=Expected.end()&&value.at("Type")== (i->Role==ReferenceRole::Disk?"VirtualDisk":"Iso"));
                CheckPath(*i,value.at("Path"));
            }
        }
        for(auto const& e:Expected)
            if(e.Role==ReferenceRole::Disk||e.Role==ReferenceRole::Optical)RequireReference(seen.count({e.Controller,e.Lun})!=0);
        for(auto const& [slot,empty]:EmptyOptical){(void)empty;RequireReference(seen.count(slot)!=0);}
        // Read the native linkage again while every file and absent-candidate
        // parent remains pinned. Then permit only the admitted native writers;
        // retain the independent no-delete handles through HCS Create/Start.
        Handles.Verify();
        for(auto const& chain:Chains)
            for(std::size_t i=0;i<chain.size();++i)
            {
                RequireReference(Handles.Disk(chain[i].Path)==chain[i].Disk);
                if(i+1<chain.size())RequireReference(Handles.ProviderParent(chain[i].Path)==chain[i+1].Identity);
            }
        Handles.OpenWriterWindow();
    }
};
}
