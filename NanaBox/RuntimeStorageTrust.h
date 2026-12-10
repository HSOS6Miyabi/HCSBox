// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerVmPathRoot.h"
#include <Windows.h>
#include <aclapi.h>
#include <winrt/base.h>
#include <filesystem>
#include <string>
#include <utility>

namespace NanaBox::RuntimeStorage
{
    namespace Fs = std::filesystem;
    inline void CheckNoReparse(Fs::path const& Path)
    {
        auto Root=HcsLayers::VmStorageFilesystemRoot(Path.wstring());
        for (auto Current = Path; !Current.empty();)
        {
            auto Attributes = ::GetFileAttributesW(Current.c_str());
            if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"The runtime service directory cannot traverse reparse points.");
            auto Parent = HcsLayers::VmStorageFilesystemParent(Current.wstring(),Root);
            if (Parent == Current.wstring()) break;
            Current = std::move(Parent);
        }
    }
    inline winrt::handle RequireProtectedStorage(Fs::path const& Path, bool ReadContents = false)
    {
        CheckNoReparse(Path);
        winrt::handle File(::CreateFileW(Path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES | (ReadContents ? GENERIC_READ : 0),
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (File.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_ATTRIBUTE_TAG_INFO Attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileAttributeTagInfo, &Attributes, sizeof(Attributes)));
        if (Attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            throw winrt::hresult_access_denied(L"Runtime service storage cannot be a reparse point.");
        FILE_STANDARD_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Information, sizeof(Information)));
        if (!Information.Directory && Information.NumberOfLinks != 1)
            throw winrt::hresult_access_denied(L"Runtime service storage cannot use hard links.");
        // Local home-user storage follows Windows access checks. An explicit
        // user ACE or inherited ACL must not invalidate an otherwise usable VM.
        // Keep this handle alive while accessing children. Omitting DELETE
        // sharing prevents the validated entry from being renamed or replaced.
        return File;
    }

    // The caller retains protected ancestor directory handles. Read the same
    // leaf handle whose identity was checked, rather than reopening it.
    inline std::string ReadProtectedText(Fs::path const& Path, DWORD MaximumBytes = 1024 * 1024)
    {
        if (!MaximumBytes) throw winrt::hresult_invalid_argument(L"A storage read limit is required.");
        auto File = RequireProtectedStorage(Path, true);
        FILE_STANDARD_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Information, sizeof(Information)));
        if (Information.Directory || Information.EndOfFile.QuadPart < 0 ||
            static_cast<ULONGLONG>(Information.EndOfFile.QuadPart) > MaximumBytes)
            throw winrt::hresult_invalid_argument(L"Protected runtime metadata exceeds its read limit.");
        std::string Text;
        char Buffer[4096];
        for (;;)
        {
            DWORD Read = 0;
            winrt::check_bool(::ReadFile(File.get(), Buffer, sizeof(Buffer), &Read, nullptr));
            if (!Read) break;
            if (Text.size() > MaximumBytes || Read > MaximumBytes - Text.size())
                throw winrt::hresult_invalid_argument(L"Protected runtime metadata exceeds its read limit.");
            Text.append(Buffer, Read);
        }
        return Text;
    }
}
