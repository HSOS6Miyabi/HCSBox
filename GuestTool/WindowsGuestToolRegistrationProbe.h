// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include "WindowsGuestToolRegistrationModel.h"

#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

namespace NanaBox::GuestToolSetup
{
    // This deliberately proves only a registration shape. No service/file
    // ownership, install task, archive, privilege or dispatch is inferred.
    inline char const* InspectDefaultRegistrationPair()
    {
        struct Handle
        {
            SC_HANDLE value{};
            ~Handle(){if(value)CloseServiceHandle(value);}
        };
        PWSTR raw=nullptr;
        auto const folderResult=SHGetKnownFolderPath(FOLDERID_ProgramFiles,KF_FLAG_DEFAULT_PATH,nullptr,&raw);
        struct Folder{PWSTR value;~Folder(){CoTaskMemFree(value);}} folder{raw};
        if (FAILED(folderResult) || !folder.value) return "Unavailable";
        auto const command=L"\""+std::wstring(folder.value)+L"\\NanaBox GuestTool\\nanabox-guest-tool.exe\" --service";
        Handle manager{OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT)};
        if (!manager.value) return "Unavailable";
        auto inspect=[&](wchar_t const* name,std::wstring const& expected)
        {
            Handle service{OpenServiceW(manager.value,name,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS)};
            if (!service.value) return GetLastError()==ERROR_SERVICE_DOES_NOT_EXIST ?
                Registration::Missing : Registration::Unavailable;
            DWORD bytes=0;
            QueryServiceConfigW(service.value,nullptr,0,&bytes);
            if (GetLastError()!=ERROR_INSUFFICIENT_BUFFER || bytes<sizeof(QUERY_SERVICE_CONFIGW) || bytes>65536)
                return Registration::Unavailable;
            std::vector<BYTE> buffer(bytes);
            auto const config=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
            if (!QueryServiceConfigW(service.value,config,bytes,&bytes)) return Registration::Unavailable;
            bool const exact=ExactDefaultRegistration(config->lpBinaryPathName ? config->lpBinaryPathName : L"",
                config->lpServiceStartName ? config->lpServiceStartName : L"",
                config->dwServiceType==SERVICE_WIN32_OWN_PROCESS,
                config->lpDependencies && *config->lpDependencies,expected);
            SERVICE_STATUS_PROCESS status{};
            DWORD needed{};
            if (!QueryServiceStatusEx(service.value,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&status),
                static_cast<DWORD>(sizeof(status)),&needed)) return Registration::Unavailable;
            bool const settled=(status.dwCurrentState==SERVICE_RUNNING && status.dwProcessId!=0) ||
                status.dwCurrentState==SERVICE_STOPPED;
            return InspectRegistration(exact, config->dwStartType==SERVICE_DISABLED, settled);
        };
        auto const core=inspect(L"NanaBoxGuestTool",command);
        auto const network=inspect(L"NanaBoxGuestNetwork",command+L" --network");
        return PairCompatibility(core,network);
    }
}
