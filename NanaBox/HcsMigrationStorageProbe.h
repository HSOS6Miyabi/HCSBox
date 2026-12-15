// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationStoragePlan.h"
#include "CheckpointDiskConsolidation.h"
#include "CheckpointArtifactConfiguration.h"
#include "NativeCheckpointRequest.h"
#include "ScsiTopology.h"
#include <bcrypt.h>
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::HcsMigration::StorageGroup
{
// Read-only configured backing-file inventory. Windows/HCS currently has no
// public per-LUN readback proving the in-kernel path. Never use this as such
// proof, or as a storage cut or a destination writer authorization.
class LocalProbe
{
    std::vector<winrt::handle> Pins;
    std::size_t Files=0;
    bool OfflinePins;
    std::vector<std::pair<HANDLE,CheckpointArtifacts::FileStamp>> FileWitnesses;
    static bool SameFile(CheckpointArtifacts::FileStamp const& a,CheckpointArtifacts::FileStamp const& b)
    {
        return a.Identity==b.Identity&&a.Creation==b.Creation&&a.Write==b.Write&&a.Change==b.Change&&a.Length==b.Length;
    }
    File Record(std::wstring const& path)
    {
        auto full=CheckpointArtifacts::Canonical(winrt::to_string(path));
        auto exact=winrt::to_string(full);
        if(exact.size()>MaximumPathBytes||Files>=MaximumBackingFiles+3)throw winrt::hresult_invalid_argument();
        ++Files;auto ancestors=CheckpointArtifacts::PinAncestors(full);
        for(auto& p:ancestors)Pins.push_back(std::move(p));
        auto pin=RuntimeStorage::RequireProtectedStorage(full);
        auto stamp=CheckpointArtifacts::Inspect(pin.get());Pins.push_back(std::move(pin));
        if(OfflinePins)
        {
            std::wstring volume(32768,L'\0');
            winrt::check_bool(::GetVolumePathNameW(full.c_str(),volume.data(),static_cast<DWORD>(volume.size())));
            if(::GetDriveTypeW(volume.c_str())!=DRIVE_FIXED)throw winrt::hresult_access_denied(L"Offline preflight requires local fixed storage.");
            winrt::handle locked(::CreateFileW(full.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(locked.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            if(!SameFile(stamp,CheckpointArtifacts::Inspect(locked.get())))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            FileWitnesses.emplace_back(locked.get(),stamp);
            Pins.push_back(std::move(locked));
        }
        return {std::move(exact),std::move(stamp.Identity),stamp.Creation};
    }
    static std::string Hash(std::string const& contents)
    {
        if(contents.empty()||contents.size()>16*1024*1024)throw winrt::hresult_invalid_argument();
        BCRYPT_ALG_HANDLE algorithm=nullptr;
        auto status=::BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0);
        if(status<0)winrt::throw_hresult(HRESULT_FROM_NT(status));
        struct Close {BCRYPT_ALG_HANDLE Value;~Close(){::BCryptCloseAlgorithmProvider(Value,0);}} close{algorithm};
        unsigned char result[32]{};
        status=::BCryptHash(algorithm,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(contents.data())),
            static_cast<ULONG>(contents.size()),result,static_cast<ULONG>(sizeof(result)));
        if(status<0)winrt::throw_hresult(HRESULT_FROM_NT(status));
        std::string value;constexpr char hex[]="0123456789abcdef";
        for(auto b:result){value+=hex[b>>4];value+=hex[b&15];}return value;
    }
    Disk ReadDisk(ScsiDeviceConfiguration const& configuration,std::wstring path)
    {
        Disk result;result.Controller=configuration.ControllerId;result.Lun=configuration.Location;
        std::set<std::string> visited;winrt::guid parentId{};
        for(;;)
        {
            if(result.Chain.size()>=32)throw winrt::hresult_invalid_argument(L"Migration preflight disk chain exceeds 32 links.");
            auto file=Record(path);
            if(!visited.emplace(file.Identity).second)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            path=winrt::to_hstring(file.Path).c_str();
            auto disk=CheckpointConsolidation::Open(path);
            auto kind=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE).VirtualStorageType.DeviceId;
            if(kind!=VIRTUAL_STORAGE_TYPE_DEVICE_VHD&&kind!=VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)throw winrt::hresult_not_implemented();
            auto id=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_IDENTIFIER).Identifier);
            if(id==winrt::guid{}||(parentId!=winrt::guid{}&&id!=parentId))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if(result.Chain.empty())
            {
                result.DiskIdentifier=CanonicalNativeCheckpointId(winrt::to_string(::FromGuid(id)));
                result.Format=kind==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?"VHD":"VHDX";
                result.VirtualBytes=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_SIZE).Size.VirtualSize;
            }
            result.Chain.push_back(std::move(file));
            auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            if(subtype==2||subtype==3)break;
            if(subtype!=4)throw winrt::hresult_not_implemented();
            path=CheckpointConsolidation::Parent(disk.get());
            parentId=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            if(parentId==winrt::guid{})throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        }
        return result;
    }
public:
    explicit LocalProbe(bool offlinePins=false):OfflinePins(offlinePins){}
    void VerifyOfflinePins()const
    {
        if(!OfflinePins||FileWitnesses.empty())throw winrt::hresult_illegal_method_call();
        for(auto const& [handle,expected]:FileWitnesses)
            if(!SameFile(expected,CheckpointArtifacts::Inspect(handle)))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    Plan Read(Owner owner,VirtualMachineConfiguration configuration,std::wstring const& configurationPath,
        std::string const& expectedDiskConfig,std::wstring const& registeredWorkingDirectory={})
    {
        if(configuration.GuestStateFile.empty()||configuration.RuntimeStateFile.empty()||!configuration.SaveStateFile.empty()||
            configuration.VirtualPMem.Configured||configuration.ScsiDevices.empty()||configuration.ScsiDevices.size()>32||
            !configuration.AdditionalHcsSettings.empty())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        auto config=CheckpointArtifacts::Canonical(winrt::to_string(configurationPath));
        auto working=registeredWorkingDirectory.empty()?std::filesystem::path(config).parent_path().wstring():
            registeredWorkingDirectory;
        if(OfflinePins&&!std::filesystem::path(working).is_absolute())throw winrt::hresult_invalid_argument();
        auto resolve=[&](std::string const& path){return ResolveCheckpointArtifactPath(path,working);};
        Plan plan;plan.Source=std::move(owner);plan.Configuration=Record(config);
        auto const before=RuntimeStorage::ReadProtectedText(config,16*1024*1024);
        if(before!=expectedDiskConfig)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        plan.ConfigurationDigest=Hash(before);
        NormalizeScsiTopology(configuration);
        for(auto const& device:configuration.ScsiDevices)
        {
            // Optical media (including empty drive declarations), raw disks
            // and unknown attachment kinds are not in this initial contract.
            if(device.Type!=ScsiDeviceType::VirtualDisk||device.Path.empty())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
            auto d=ReadDisk(device,resolve(device.Path));Plan::Slot slot{d.Controller,d.Lun};
            if(!plan.Disks.emplace(std::move(slot),std::move(d)).second)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
        }
        plan.Vmgs=Record(resolve(configuration.GuestStateFile));
        plan.RuntimeState=Record(resolve(configuration.RuntimeStateFile));
        if(RuntimeStorage::ReadProtectedText(config,16*1024*1024)!=before)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        (void)plan.Describe();return plan;
    }
};
}
