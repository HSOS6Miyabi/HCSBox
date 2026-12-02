// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerApi.h"
#include "HcsLayerStore.h"
#include <virtdisk.h>
#include <exception>
#pragma comment(lib, "virtdisk.lib")

namespace NanaBox::HcsLayers
{
// Enable mount management on a private thread token, preserving any existing
// impersonation. Never adjust the process token shared with concurrent work.
class OverlayVolumePrivilege
{
    winrt::handle Previous, Effective;
    bool Installed = false;
public:
    OverlayVolumePrivilege()
    {
        HANDLE raw = nullptr;
        if (::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, TRUE, &raw))
            Previous.attach(raw);
        else
        {
            auto error = ::GetLastError();
            if (error != ERROR_NO_TOKEN) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        winrt::handle process;
        if (!Previous)
        {
            winrt::check_bool(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &raw));
            process.attach(raw);
        }
        winrt::check_bool(::DuplicateTokenEx(Previous ? Previous.get() : process.get(),
            TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES | TOKEN_IMPERSONATE, nullptr, SecurityImpersonation, TokenImpersonation, &raw));
        Effective.attach(raw);
        TOKEN_PRIVILEGES privileges{}; privileges.PrivilegeCount = 1;
        winrt::check_bool(::LookupPrivilegeValueW(nullptr, L"SeManageVolumePrivilege", &privileges.Privileges[0].Luid));
        privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ::SetLastError(ERROR_SUCCESS);
        winrt::check_bool(::AdjustTokenPrivileges(Effective.get(), FALSE, &privileges, 0, nullptr, nullptr));
        auto error = ::GetLastError();
        if (error != ERROR_SUCCESS) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        winrt::check_bool(::SetThreadToken(nullptr, Effective.get())); Installed = true;
    }
    ~OverlayVolumePrivilege() noexcept
    {
        // Failing to restore the caller's token must not let this thread carry
        // elevated volume privileges into unrelated work after this operation.
        if (Installed && !::SetThreadToken(nullptr, Previous ? Previous.get() : nullptr)) std::terminate();
    }
    OverlayVolumePrivilege(OverlayVolumePrivilege const&) = delete;
    OverlayVolumePrivilege& operator=(OverlayVolumePrivilege const&) = delete;
};
// Deliberately no destructor detach: permanent attachments are durable owned
// resources, released only by an explicit revisioned operation or recovery.
// The caller keeps Store locked from admission through the native operation.
class OverlayDisk
{
    winrt::handle Directory, File, Disk, Volume;
    std::wstring VolumePath;
    std::string VolumeIdentity;
public:
    OverlayDisk(Store& store, nlohmann::json const& witness, std::string const& identity)
    {
        Directory = store.PinOwnedDirectory(witness);
        auto path = store.LayerPath(witness.at("LayerId").get<std::string>()) / L"scratch.vhdx";
        File = RuntimeStorage::RequireProtectedStorage(path);
        if (identity.empty() || CheckpointArtifacts::Inspect(File.get()).Identity != identity) throw winrt::hresult_access_denied();
        CheckpointMaintenance::RequireDiskAllowed(path.wstring());
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
        OPEN_VIRTUAL_DISK_PARAMETERS parameters{}; parameters.Version = OPEN_VIRTUAL_DISK_VERSION_1;
        parameters.Version1.RWDepth = 1;
        HANDLE raw = nullptr;
        auto access = static_cast<VIRTUAL_DISK_ACCESS_MASK>(VIRTUAL_DISK_ACCESS_ATTACH_RW | VIRTUAL_DISK_ACCESS_DETACH | VIRTUAL_DISK_ACCESS_GET_INFO);
        winrt::check_win32(::OpenVirtualDisk(&type, path.c_str(), access, OPEN_VIRTUAL_DISK_FLAG_NONE, &parameters, &raw));
        Disk.attach(raw);
        if (CheckpointArtifacts::Inspect(File.get()).Identity != identity) throw winrt::hresult_access_denied();
    }
    HANDLE Handle() const { return Disk.get(); }
    bool Loaded() const
    {
        GET_VIRTUAL_DISK_INFO info{}; info.Version = GET_VIRTUAL_DISK_INFO_IS_LOADED;
        ULONG size = sizeof(info);
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(), &size, &info, nullptr));
        return info.IsLoaded != FALSE;
    }
    void Attach()
    {
        if (Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        ATTACH_VIRTUAL_DISK_PARAMETERS parameters{}; parameters.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        auto flags = static_cast<ATTACH_VIRTUAL_DISK_FLAG>(ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER | ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME);
        winrt::check_win32(::AttachVirtualDisk(Disk.get(), nullptr, flags, 0, &parameters, nullptr));
        if (!Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING));
    }
    // The mount is discovered through the identity-pinned owned VHD handle.
    // Caller mount paths, drive letters and physical disks are never accepted.
    void ObserveVolume(Api& api, std::string const& expectedPath, std::string const& expectedIdentity)
    {
        if (!Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
        auto mount = api.MountPath(Disk.get());
        constexpr wchar_t prefix[] = L"\\\\?\\Volume{";
        if (mount.size() != 49 || ::_wcsnicmp(mount.c_str(), prefix, 11) || mount[47] != L'}' || mount[48] != L'\\')
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), L"HCS did not return a volume GUID mount point.");
        mount = std::wstring(prefix) + std::wstring(winrt::to_hstring(CanonicalNativeCheckpointId(winrt::to_string(mount.substr(11, 36))))) + L"}\\";
        // Open the root directory through the handle-derived GUID. FileIdInfo on
        // the directory binds the observed volume and root, not a path string.
        winrt::handle root(::CreateFileW(mount.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (root.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_ID_INFO stamp{}; FILE_STANDARD_INFO standard{}; FILE_ATTRIBUTE_TAG_INFO tag{};
        winrt::check_bool(::GetFileInformationByHandleEx(root.get(), FileIdInfo, &stamp, sizeof(stamp)));
        winrt::check_bool(::GetFileInformationByHandleEx(root.get(), FileStandardInfo, &standard, sizeof(standard)));
        winrt::check_bool(::GetFileInformationByHandleEx(root.get(), FileAttributeTagInfo, &tag, sizeof(tag)));
        if (!standard.Directory || standard.DeletePending || (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw winrt::hresult_access_denied();
        constexpr char hex[] = "0123456789abcdef";
        auto identity = std::to_string(stamp.VolumeSerialNumber) + ":";
        for (auto byte : stamp.FileId.Identifier) { identity += hex[byte >> 4]; identity += hex[byte & 15]; }
        if ((!expectedPath.empty() && ::_wcsicmp(mount.c_str(), std::wstring(winrt::to_hstring(expectedPath)).c_str())) ||
            (!expectedIdentity.empty() && expectedIdentity != identity)) throw winrt::hresult_access_denied();
        VolumePath = std::move(mount); VolumeIdentity = std::move(identity); Volume = std::move(root);
    }
    std::wstring const& MountPath() const { return VolumePath; }
    std::string const& MountIdentity() const { return VolumeIdentity; }
    void Detach()
    {
        Volume.close();
        winrt::check_win32(::DetachVirtualDisk(Disk.get(), DETACH_VIRTUAL_DISK_FLAG_NONE, 0));
        if (Loaded()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The owned overlay disk is still mounted.");
    }
};
} // namespace NanaBox::HcsLayers
