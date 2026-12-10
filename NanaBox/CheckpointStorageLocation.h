// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerVmPathRoot.h"
#include "RuntimeStorageTrust.h"
#include "RuntimeControl.h"
#include "Utils.h"
#include <sddl.h>
#include <ShlObj.h>
#include <vector>

namespace NanaBox
{
    // Bulk VHD/VMRS data may use a selected local volume. Catalogs and journals
    // remain in the fixed protected metadata store. Keep this object alive
    // throughout the transaction so names passed to native APIs stay pinned.
    class CheckpointStorageLocation
    {
        std::vector<winrt::handle> Guards;
        void PinAncestors(std::filesystem::path current)
        {
            auto root=HcsLayers::VmStorageFilesystemRoot(current.wstring());
            unsigned depth=0;
            while(!current.empty())
            {
                winrt::handle handle(::CreateFileW(current.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                if(handle.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO tag{};
                winrt::check_bool(::GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
                if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                    throw winrt::hresult_access_denied(L"Checkpoint storage cannot traverse a linked directory.");
                // Honor ordinary Windows access rights; local user/ancestor ACLs
                // are not subject to an additional principal allowlist.
                Guards.emplace_back(std::move(handle));if(++depth>128)throw winrt::hresult_invalid_argument();
                auto parent=HcsLayers::VmStorageFilesystemParent(current.wstring(),root);if(parent==current.wstring())break;current=std::move(parent);
            }
        }
        void ProtectedDirectory(std::filesystem::path const& path)
        {
            PSECURITY_DESCRIPTOR descriptor=nullptr;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",SDDL_REVISION_1,&descriptor,nullptr));
            struct Free{PSECURITY_DESCRIPTOR Value;~Free(){::LocalFree(Value);}} free{descriptor};
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor,FALSE};
            if(!::CreateDirectoryW(path.c_str(),&attributes)&&::GetLastError()!=ERROR_ALREADY_EXISTS)winrt::throw_last_error();
            // Keep file identity checks without rewriting existing folder ACLs.
            Guards.emplace_back(RuntimeStorage::RequireProtectedStorage(path));
        }
    public:
        std::wstring Path;
        CheckpointStorageLocation(std::wstring const& configuration,std::string const& selected,std::wstring const& defaultDirectory)
        {
            std::wstring location;
            if(selected.empty())
            {
                bool safe = true;
                try { PinAncestors(std::filesystem::path(defaultDirectory)); }
                catch (winrt::hresult_error const& error)
                {
                    if (error.code() != E_ACCESSDENIED) throw;
                    safe = false;
                    Guards.clear();
                }
                if (safe)
                {
                    Path=defaultDirectory;
                    Guards.emplace_back(RuntimeStorage::RequireProtectedStorage(Path));
                    return;
                }
                // Select a safe destination for NEW bulk outputs only. Catalogs,
                // journals and old checkpoint paths are never migrated, reset
                // or discarded when ProgramData's parents are untrusted.
                PWSTR folder = nullptr;
                winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &folder));
                struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{folder};
                location = folder;
            }
            else location=std::wstring(winrt::to_hstring(selected));
            if(location.size()<3||location.size()>32767||location.find(L'\0')!=std::wstring::npos||
                !((location[0]>=L'A'&&location[0]<=L'Z')||(location[0]>=L'a'&&location[0]<=L'z'))||
                location[1]!=L':'||(location[2]!=L'\\'&&location[2]!=L'/')||location.find(L':',2)!=std::wstring::npos)
                throw winrt::hresult_invalid_argument(L"Choose an absolute folder on a local fixed volume for checkpoint storage.");
            auto root=std::filesystem::path(::GetAbsolutePath(location));auto volume=HcsLayers::VmStorageFilesystemRoot(root.wstring());
            if(::GetDriveTypeW(volume.c_str())!=DRIVE_FIXED)throw winrt::hresult_invalid_argument(L"Checkpoint bulk storage requires a local fixed volume.");
            PinAncestors(root);auto base=root/L"NanaBox.Checkpoints";ProtectedDirectory(base);
            auto key=RuntimeControlPipe(::GetAbsolutePath(configuration));key=key.substr(key.find_last_of(L'.')+1);
            auto machine=base/key;ProtectedDirectory(machine);Path=machine.wstring();
        }
    };
}
