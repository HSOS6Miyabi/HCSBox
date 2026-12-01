// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerStore.h"
#include <virtdisk.h>
#pragma comment(lib, "virtdisk.lib")

namespace NanaBox::HcsLayers
{
// Internal managed scratch disk primitive. This never enrolls physical disks,
// imported VM disks or caller-supplied paths for destructive layer formatting.
// The caller keeps Store locked through use so a maintenance reservation
// cannot appear after preflight and before a native operation.
class VirtualDisk
{
    winrt::handle Directory, File, Disk, Removal;
    std::filesystem::path Path;
public:
    VirtualDisk(Store& store, nlohmann::json const& directoryWitness, bool create,
                std::uint64_t capacity, std::string const& expectedFileIdentity = {}, bool deletionOnly = false)
    {
        if(create&&deletionOnly)throw winrt::hresult_invalid_argument();
        Directory = store.PinOwnedDirectory(directoryWitness);
        Path = store.LayerPath(directoryWitness.at("LayerId").get<std::string>()) / L"scratch.vhdx";
        if (create)
        {
            if (capacity < 64ULL * 1024 * 1024 || capacity > 16ULL * 1024 * 1024 * 1024 * 1024 ||
                capacity % (1024 * 1024) || !expectedFileIdentity.empty())
                throw winrt::hresult_invalid_argument();
            CheckpointArtifacts::CreationSecurity security;
            VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
            CREATE_VIRTUAL_DISK_PARAMETERS parameters{};
            parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
            winrt::check_hresult(::CoCreateGuid(&parameters.Version2.UniqueId));
            parameters.Version2.MaximumSize = capacity;
            parameters.Version2.SectorSizeInBytes = 512;
            parameters.Version2.PhysicalSectorSizeInBytes = 4096;
            HANDLE raw = nullptr;
            auto error = ::CreateVirtualDisk(&type, Path.c_str(), VIRTUAL_DISK_ACCESS_NONE,
                security.Descriptor, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &parameters, nullptr, &raw);
            // CreateVirtualDisk does not overwrite an existing scratch disk.
            winrt::check_win32(error); Disk.attach(raw);
        }
        else if (expectedFileIdentity.empty())
            throw winrt::hresult_invalid_argument(L"A persisted scratch disk identity is required.");
        File = RuntimeStorage::RequireProtectedStorage(Path);
        auto stamp = CheckpointArtifacts::Inspect(File.get());
        if (!create && stamp.Identity != expectedFileIdentity) throw winrt::hresult_access_denied();
        if (!create) CheckpointMaintenance::RequireDiskAllowed(Path.wstring());
        // Recovery deletion skips the writable VHD open. The exclusive DELETE
        // lease below proves no live consumer can retain the file.
        if(deletionOnly)return;
        if (!create)
        {
            VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
            OPEN_VIRTUAL_DISK_PARAMETERS parameters{}; parameters.Version = OPEN_VIRTUAL_DISK_VERSION_2;
            parameters.Version2.GetInfoOnly = FALSE; parameters.Version2.ReadOnly = FALSE;
            HANDLE raw = nullptr;
            winrt::check_win32(::OpenVirtualDisk(&type, Path.c_str(), VIRTUAL_DISK_ACCESS_NONE,
                OPEN_VIRTUAL_DISK_FLAG_NONE, &parameters, &raw));
            Disk.attach(raw);
        }
        GET_VIRTUAL_DISK_INFO info{}; info.Version = GET_VIRTUAL_DISK_INFO_IS_LOADED;
        ULONG size = sizeof(info);
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(), &size, &info, nullptr));
        if (info.IsLoaded) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
            L"Detach the managed scratch disk before changing its container partition.");
    }
    HANDLE Handle() const { return Disk.get(); }
    std::string Identity() const { return CheckpointArtifacts::Inspect(File.get()).Identity; }
    void PrepareRemoval()
    {
        auto identity=Identity();
        Disk.close();File.close();
        // Acquire an exclusive DELETE handle and recheck identity. A mounted
        // disk or any other open consumer makes this fail without deleting it.
        winrt::handle exclusive(::CreateFileW(Path.c_str(),DELETE|READ_CONTROL|FILE_READ_ATTRIBUTES,
            0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(exclusive.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(exclusive.get());
        if(CheckpointArtifacts::Inspect(exclusive.get()).Identity!=identity)throw winrt::hresult_access_denied();
        Removal=std::move(exclusive);
    }
    void Remove()
    {
        if(!Removal)throw winrt::hresult_illegal_method_call(L"Acquire the scratch disk deletion lease first.");
        FILE_DISPOSITION_INFO disposition{TRUE};
        winrt::check_bool(::SetFileInformationByHandle(Removal.get(),FileDispositionInfo,&disposition,sizeof(disposition)));
        Removal.close();
        if(::GetFileAttributesW(Path.c_str())!=INVALID_FILE_ATTRIBUTES)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Scratch disk deletion is not confirmed.");
        auto error=::GetLastError();
        if(error!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    VirtualDisk(VirtualDisk const&) = delete;
    VirtualDisk& operator=(VirtualDisk const&) = delete;
};
} // namespace NanaBox::HcsLayers
