// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationStartFence.h"
#include "HcsLayerStore.h"

namespace NanaBox::HcsMigration
{
inline void RequireSourceStartAdmission(std::string const& namespaceId,std::string const& kernelId)
{
    HcsLayers::Store store(HcsLayers::Store::OpenMode::Existing);
    if(!store.Exists())return;
    auto path=store.RootPath()/L"native-live-migration.json";
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {
        auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    try
    {
        auto journal=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        if(!SourceStartFenced(journal,namespaceId,kernelId))return;
    }
    catch(...)
    {
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
            L"Migration source-start evidence is invalid or unavailable. Start is blocked; retain the journal for verified administrative reconciliation.");
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),
        L"This source identity is fenced by a migration session, including completed transfers. A new runtime epoch cannot release it. Verified target fencing or return migration requires administrative reconciliation; this version does not provide that operation.");
}
}
