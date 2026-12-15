// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "DelegatedColdStartPathRules.h"
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <winrt/base.h>
#include <filesystem>
#include <vector>
#include <string>
#include <utility>

namespace NanaBox::DelegatedColdStart
{
    // This is intentionally not RuntimeStorage::RequireProtectedStorage,
    // which permits home-user ownership and write ACEs by design.
    class StoragePin
    {
        std::vector<winrt::handle> Handles;

    public:
        static void CheckAcl(HANDLE file, bool directory, bool leaf)
        {
            PSID owner = nullptr;
            PACL acl = nullptr;
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            winrt::check_win32(::GetSecurityInfo(file, SE_FILE_OBJECT,
                OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr, &acl, nullptr, &descriptor));
            struct Local { void* value; ~Local() { if (value) ::LocalFree(value); } } freeDescriptor{descriptor};
            PSID installer = nullptr;
            winrt::check_bool(::ConvertStringSidToSidW(
                L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &installer));
            Local freeInstaller{installer};
            auto trusted = [installer](PSID sid)
            {
                return sid && ::IsValidSid(sid) && (::IsWellKnownSid(sid, WinLocalSystemSid) ||
                    ::IsWellKnownSid(sid, WinBuiltinAdministratorsSid) || ::EqualSid(sid, installer));
            };
            if (!trusted(owner) || !acl || !::IsValidAcl(acl)) throw winrt::hresult_access_denied();
            GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            // A nonterminal directory can let users create unrelated sibling
            // directories (Windows drive-root default), never replace the
            // pinned existing child or retarget an ancestor.
            ACCESS_MASK forbidden = DELETE | WRITE_DAC | WRITE_OWNER | FILE_WRITE_DATA |
                FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD;
            if (!directory || leaf) forbidden |= FILE_APPEND_DATA;
            for (DWORD index = 0; index < acl->AceCount; ++index)
            {
                void* raw = nullptr;
                winrt::check_bool(::GetAce(acl, index, &raw));
                auto header = static_cast<ACE_HEADER const*>(raw);
                if ((header->AceFlags & INHERIT_ONLY_ACE) || header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
                if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) throw winrt::hresult_access_denied();
                auto ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
                auto mask = ace->Mask;
                ::MapGenericMask(&mask, &mapping);
                auto sid = &ace->SidStart;
                if (!::IsValidSid(sid) || (!trusted(sid) && (mask & forbidden)))
                    throw winrt::hresult_access_denied(L"Delegated start requires administrator-owned, non-user-writable storage.");
            }
        }

        static void RequireLocal(std::filesystem::path const& path)
        {
            auto native = path.wstring();
            if (!IsOrdinaryDrivePath(native) || native.size() == 3 ||
                ::GetDriveTypeW(native.substr(0, 3).c_str()) != DRIVE_FIXED)
                throw winrt::hresult_access_denied(L"Delegated start requires an ordinary fixed local path.");
        }

        StoragePin() = default;
        explicit StoragePin(std::filesystem::path const& path, bool directory)
        {
            auto native = path.wstring();
            RequireLocal(path);
            std::size_t end = 3;
            for (;;)
            {
                bool leaf = end == native.size();
                auto exact = native.substr(0, end);
                winrt::handle file(::CreateFileW(exact.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
                if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
                FILE_ATTRIBUTE_TAG_INFO attrs{};
                FILE_STANDARD_INFO info{};
                winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &attrs, sizeof(attrs)));
                winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &info, sizeof(info)));
                bool requireDirectory = !leaf || directory;
                if (info.DeletePending || (attrs.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                    (info.Directory != 0) != requireDirectory || (!requireDirectory && info.NumberOfLinks != 1))
                    throw winrt::hresult_access_denied();
                std::wstring final(32768, L'\0');
                auto length = ::GetFinalPathNameByHandleW(file.get(), final.data(),
                    static_cast<DWORD>(final.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                if (!length || length >= final.size()) throw winrt::hresult_access_denied();
                final.resize(length);
                if (::_wcsicmp(final.c_str(), (L"\\\\?\\" + exact).c_str()))
                    throw winrt::hresult_access_denied(L"Delegated startup path resolved to an unexpected location.");
                CheckAcl(file.get(), requireDirectory, leaf);
                Handles.push_back(std::move(file));
                if (leaf) break;
                if (Handles.size() > 128) throw winrt::hresult_access_denied();
                end = native.find(L'\\', end == 3 ? end : end + 1);
                if (end == native.npos) end = native.size();
            }
        }
    };
}
