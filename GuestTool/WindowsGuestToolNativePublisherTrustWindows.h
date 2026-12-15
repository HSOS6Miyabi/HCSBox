// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#include "WindowsGuestToolNativeRendezvous.h"

namespace NanaBox::GuestToolOwnedUpdate::PublisherTrust
{
    inline void RequireSystemTrustObject(HANDLE object,bool directory)
    {
        BY_HANDLE_FILE_INFORMATION info{};
        if(!::GetFileInformationByHandle(object,&info)||
           (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
           ((info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0)!=directory||
           (!directory&&info.nNumberOfLinks!=1))
            Detail::Fail(L"Untrusted publisher trust store object",ERROR_ACCESS_DENIED);

        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
        const auto status=::GetSecurityInfo(object,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|
            DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor);
        struct Free {PSECURITY_DESCRIPTOR Value;~Free(){if(Value)::LocalFree(Value);}} release{descriptor};
        SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision{};PVOID entry=nullptr;
        if(status!=ERROR_SUCCESS||!owner||!::IsWellKnownSid(owner,WinLocalSystemSid)||
           !acl||!::IsValidAcl(acl)||acl->AceCount!=1||
           !::GetSecurityDescriptorControl(descriptor,&control,&revision)||!(control&SE_DACL_PROTECTED)||
           !::GetAce(acl,0,&entry))
            Detail::Fail(L"Publisher trust store is not private to LocalSystem",ERROR_ACCESS_DENIED);
        auto const* ace=static_cast<ACCESS_ALLOWED_ACE const*>(entry);
        // Exact explicit SYSTEM full-control ACE; no inheritance or extra trustees.
        constexpr auto SystemAceBytes=sizeof(ACCESS_ALLOWED_ACE)-sizeof(DWORD)+12u;
        if(ace->Header.AceType!=ACCESS_ALLOWED_ACE_TYPE||ace->Header.AceFlags!=0||
           ace->Header.AceSize!=SystemAceBytes||ace->Mask!=FILE_ALL_ACCESS||
           !::IsWellKnownSid(const_cast<DWORD*>(&ace->SidStart),WinLocalSystemSid))
            Detail::Fail(L"Publisher trust store has a noncanonical access entry",ERROR_ACCESS_DENIED);
    }

    // No registration, writes, caller path, remote refresh, or fallback.
    inline Config LoadConfiguredPublisher()
    {
        Detached::RequireSystem(::GetCurrentProcess());
        wchar_t system[32768]{};
        const auto length=::GetSystemDirectoryW(system,32768);
        if(!length||length>=32768)Detail::Fail(L"Cannot locate the protected publisher trust root");
        auto const systemPath=std::wstring(system,length);
        Detail::FileHandle root,directory,file;
        root.value=::CreateFileW(systemPath.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if(root.value==INVALID_HANDLE_VALUE||!::GetFileInformationByHandle(root.value,&info)||
           (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))
            Detail::Fail(L"Cannot pin Windows system directory for publisher trust");
        auto const path=systemPath+L"\\NanaBoxGuestNativeTrust";
        directory.value=::CreateFileW(path.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        if(directory.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Native publisher trust is not provisioned");
        RequireSystemTrustObject(directory.value,true);
        file.value=::CreateFileW((path+L"\\stable-x64-v1.bin").c_str(),GENERIC_READ|READ_CONTROL,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(file.value==INVALID_HANDLE_VALUE)Detail::Fail(L"Cannot open native publisher trust record");
        RequireSystemTrustObject(file.value,false);
        Record bytes{};LARGE_INTEGER size{};DWORD read=0;
        if(!::GetFileSizeEx(file.value,&size)||size.QuadPart!=static_cast<LONGLONG>(bytes.size())||
           !::ReadFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr)||read!=bytes.size())
            Detail::Fail(L"Invalid native publisher trust record size",ERROR_INVALID_DATA);
        auto const config=Decode(bytes.data(),bytes.size(),HashNativeStage,[](Pin const& key)
        {
            return WithNativePublisher(key,[](BCRYPT_KEY_HANDLE){return true;});
        });
        if(!config)Detail::Fail(L"Invalid native publisher trust record",ERROR_INVALID_DATA);
        return *config;
    }
}
#endif
