// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemMaintenanceRpc.h"
#include "NanaBox.GuestFilesystemMaintenance.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <rpcasync.h>
#include <winrt/base.h>
#pragma comment(lib,"rpcrt4.lib")
#pragma comment(lib,"advapi32.lib")

namespace NanaBox::GuestFilesystemMaintenanceRpc
{
    inline constexpr wchar_t Endpoint[]=L"NanaBox.GuestFilesystem.Maintenance.v1";
    inline void Check(RPC_STATUS status){if(status)winrt::throw_hresult(HRESULT_FROM_WIN32(status));}
    inline std::uint64_t Creation(HANDLE process)
    {FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(process,&created,&exited,&kernel,&user));return(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime;}
    inline std::wstring InstalledHost()
    {
        // Repair may authenticate only the protected pending candidate. The
        // installer independently verifies its entire manifest before execution.
        return GuestFilesystemSession::Installed(true,true).Host;
    }
}
