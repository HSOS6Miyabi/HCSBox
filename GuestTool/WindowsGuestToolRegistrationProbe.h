// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <string>
#include <cstddef>
#include <vector>
#include "WindowsGuestToolRegistrationModel.h"

#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

namespace NanaBox::GuestToolSetup
{
    // This deliberately proves only a registration shape. No service/file
    // ownership, install task, archive, privilege or dispatch is inferred.
    inline ServiceAcl InspectServiceConfigAcl(SC_HANDLE service)
    {
        constexpr auto flags=OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION;
        DWORD needed{};
        QueryServiceObjectSecurity(service,flags,nullptr,0,&needed);
        if (GetLastError()!=ERROR_INSUFFICIENT_BUFFER || !needed || needed>8192) return ServiceAcl::Unverified;
        std::vector<BYTE> bytes(needed);
        auto descriptor=static_cast<PSECURITY_DESCRIPTOR>(bytes.data());
        if (!QueryServiceObjectSecurity(service,flags,descriptor,needed,&needed) ||
            !IsValidSecurityDescriptor(descriptor)) return ServiceAcl::Unverified;
        PSID owner=nullptr;
        PACL dacl=nullptr;
        BOOL ownerDefaulted{}, present{}, daclDefaulted{};
        if (!GetSecurityDescriptorOwner(descriptor,&owner,&ownerDefaulted) ||
            !GetSecurityDescriptorDacl(descriptor,&present,&dacl,&daclDefaulted)) return ServiceAcl::Unverified;
        auto privileged=[](PSID sid)
        {
            return sid && IsValidSid(sid) &&
                (IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinBuiltinAdministratorsSid));
        };
        auto proof=BeginServiceAcl(privileged(owner),present && dacl);
        if (proof==ServiceAcl::NonDefault) return proof;
        if (!IsValidAcl(dacl)||dacl->AceCount>128) return ServiceAcl::Unverified;
        constexpr DWORD configWrite=SERVICE_CHANGE_CONFIG|WRITE_DAC|WRITE_OWNER|DELETE|GENERIC_WRITE|GENERIC_ALL;
        for (DWORD i=0;i<dacl->AceCount;++i)
        {
            void* raw=nullptr;
            if (!GetAce(dacl,i,&raw)) return ServiceAcl::Unverified;
            auto const header=static_cast<ACE_HEADER const*>(raw);
            if (header->AceType==ACCESS_DENIED_ACE_TYPE) continue; // Never grants rights.
            if (header->AceType!=ACCESS_ALLOWED_ACE_TYPE)
            {
                proof=ObserveServiceAce(proof,AceKind::Other,false,false);
                continue;
            }
            constexpr auto sidOffset=offsetof(ACCESS_ALLOWED_ACE,SidStart);
            if (header->AceSize<sidOffset+8) return ServiceAcl::Unverified;
            auto const ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);
            PSID sid=&ace->SidStart;
            if (GetSidLengthRequired(*GetSidSubAuthorityCount(sid))>header->AceSize-sidOffset ||
                !IsValidSid(sid)) return ServiceAcl::Unverified;
            proof=ObserveServiceAce(proof,AceKind::Allow,privileged(sid),(ace->Mask&configWrite)!=0);
        }
        return proof;
    }

    inline char const* InspectDefaultRegistrationPair(bool withServiceAcl, ServiceAcl& evidence)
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
        auto inspect=[&](wchar_t const* name,std::wstring const& expected,ServiceAcl& acl)
        {
            constexpr DWORD query=SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS;
            Handle service{};
            if (withServiceAcl) service.value=OpenServiceW(manager.value,name,query|READ_CONTROL);
            bool const canReadAcl=service.value!=nullptr;
            if (!service.value) service.value=OpenServiceW(manager.value,name,query);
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
            if (exact && canReadAcl) acl=InspectServiceConfigAcl(service.value);
            return InspectRegistration(exact, config->dwStartType==SERVICE_DISABLED, settled);
        };
        auto coreAcl=ServiceAcl::Unverified, networkAcl=ServiceAcl::Unverified;
        auto const core=inspect(L"NanaBoxGuestTool",command,coreAcl);
        auto const network=inspect(L"NanaBoxGuestNetwork",command+L" --network",networkAcl);
        evidence=PairServiceAcl(coreAcl,networkAcl);
        return PairCompatibility(core,network);
    }
}
