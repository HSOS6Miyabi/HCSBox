// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <winrt/base.h>

namespace NanaBox
{
// Cross-session administrative serialization. Validate an existing object's
// owner and complete ACL before trusting a predictable global object name.
class ProtectedMachineMutex
{
    winrt::handle Mutex;
    bool Held = false;
    static bool Trusted(PSID sid)
    { return sid && (::IsWellKnownSid(sid, WinLocalSystemSid) || ::IsWellKnownSid(sid, WinBuiltinAdministratorsSid)); }
    struct Descriptor
    { PSECURITY_DESCRIPTOR Value = nullptr; ~Descriptor() { if (Value) ::LocalFree(Value); } };
public:
    explicit ProtectedMachineMutex(wchar_t const* name, DWORD timeout = 5000)
    {
        Descriptor desired;
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &desired.Value, nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), desired.Value, FALSE};
        Mutex.attach(::CreateMutexW(&attributes, FALSE, name)); winrt::check_bool(bool(Mutex));
        Descriptor actual; PSID owner = nullptr; PACL acl = nullptr;
        winrt::check_win32(::GetSecurityInfo(Mutex.get(), SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &acl, nullptr, &actual.Value));
        if (!Trusted(owner) || !acl || !::IsValidAcl(acl) || acl->AceCount != 2) throw winrt::hresult_access_denied();
        bool system = false, admin = false;
        for (DWORD index = 0; index < acl->AceCount; ++index)
        {
            void* raw = nullptr; winrt::check_bool(::GetAce(acl, index, &raw));
            auto header = static_cast<ACE_HEADER*>(raw);
            if (header->AceFlags || header->AceType != ACCESS_ALLOWED_ACE_TYPE) throw winrt::hresult_access_denied();
            auto allowed = static_cast<ACCESS_ALLOWED_ACE*>(raw);
            if (!Trusted(&allowed->SidStart) || (allowed->Mask != GENERIC_ALL && allowed->Mask != MUTEX_ALL_ACCESS))
                throw winrt::hresult_access_denied();
            system = system || ::IsWellKnownSid(&allowed->SidStart, WinLocalSystemSid);
            admin = admin || ::IsWellKnownSid(&allowed->SidStart, WinBuiltinAdministratorsSid);
        }
        if (!system || !admin) throw winrt::hresult_access_denied();
        auto wait = ::WaitForSingleObject(Mutex.get(), timeout);
        if (wait == WAIT_TIMEOUT) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Another host network operation is in progress.");
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) winrt::throw_last_error();
        Held = true;
    }
    ~ProtectedMachineMutex() { if (Held) ::ReleaseMutex(Mutex.get()); }
    ProtectedMachineMutex(ProtectedMachineMutex const&) = delete;
    ProtectedMachineMutex& operator=(ProtectedMachineMutex const&) = delete;
};
}
