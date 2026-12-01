// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define NOMINMAX
#include <Windows.h>
#include <cstddef>
#include <exception>
#include <thread>
#include <vector>
#include <iostream>
#include <stdexcept>
#include <sddl.h>
#include "HcsLayerOverlayDisk.h"

namespace
{
    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value) ::CloseHandle(Value); }
        Handle() = default;
        Handle(Handle const&) = delete;
        Handle& operator=(Handle const&) = delete;
    };

    void Check(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    struct PrivilegeSnapshot
    {
        bool Present = false;
        DWORD Attributes = 0;
        friend bool operator==(PrivilegeSnapshot const&, PrivilegeSnapshot const&) = default;
    };

    PrivilegeSnapshot ReadManageVolume(HANDLE token, LUID const& luid)
    {
        DWORD bytes = 0;
        (void)::GetTokenInformation(token, TokenPrivileges, nullptr, 0, &bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(TOKEN_PRIVILEGES))
            throw std::runtime_error("Could not size token privilege query");
        std::vector<std::byte> storage(bytes);
        if (!::GetTokenInformation(token, TokenPrivileges, storage.data(), bytes, &bytes))
            throw std::runtime_error("Could not read token privileges");
        auto privileges = reinterpret_cast<TOKEN_PRIVILEGES const*>(storage.data());
        for (DWORD index = 0; index < privileges->PrivilegeCount; ++index)
            if (privileges->Privileges[index].Luid.LowPart == luid.LowPart &&
                privileges->Privileges[index].Luid.HighPart == luid.HighPart)
                return {true, privileges->Privileges[index].Attributes};
        return {};
    }

    bool SyntheticFileAccess(HANDLE token, DWORD desired)
    {
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:SYG:SYD:P(A;;FR;;;WD)", SDDL_REVISION_1, &descriptor, nullptr))
            throw std::runtime_error("Could not create synthetic volume-root ACL");
        struct FreeDescriptor { PSECURITY_DESCRIPTOR Value; ~FreeDescriptor() { ::LocalFree(Value); } } free{descriptor};
        GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        DWORD bytes = sizeof(PRIVILEGE_SET) + sizeof(LUID_AND_ATTRIBUTES) * 4;
        std::vector<std::byte> privileges(bytes);
        DWORD granted = 0;
        BOOL access = FALSE;
        if (!::AccessCheck(descriptor, token, desired, &mapping,
            reinterpret_cast<PPRIVILEGE_SET>(privileges.data()), &bytes, &granted, &access))
            throw std::runtime_error("AccessCheck failed for synthetic volume-root ACL");
        return access != FALSE;
    }

    void ControlledNotAllAssignedAndExistingImpersonationIsPreserved()
    {
        LUID manageVolume{};
        Check(::LookupPrivilegeValueW(nullptr, SE_MANAGE_VOLUME_NAME, &manageVolume),
            "Could not resolve SeManageVolumePrivilege");

        Handle processToken;
        Check(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE,
            &processToken.Value), "Could not open process token for restricted fixture");
        auto processBefore = ReadManageVolume(processToken.Value, manageVolume);

        LUID_AND_ATTRIBUTES remove{manageVolume, 0};
        Handle restrictedPrimary;
        Check(::CreateRestrictedToken(processToken.Value, 0, 0, nullptr, 1, &remove, 0, nullptr,
            &restrictedPrimary.Value), "Could not create token without manage-volume privilege");
        auto restrictedPrivilege = ReadManageVolume(restrictedPrimary.Value, manageVolume);
        Check(!restrictedPrivilege.Present, "Synthetic restricted token retained SeManageVolumePrivilege");

        Handle restrictedImpersonation;
        Check(::DuplicateTokenEx(restrictedPrimary.Value, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE,
            nullptr, SecurityImpersonation, TokenImpersonation, &restrictedImpersonation.Value),
            "Could not create synthetic impersonation token");

        bool checkedThread = false;
        std::exception_ptr threadError;
        std::thread worker([&]
        {
            if (!::SetThreadToken(nullptr, restrictedImpersonation.Value))
            {
                threadError = std::make_exception_ptr(std::runtime_error("Could not install isolated test-thread token"));
                return;
            }
            struct ClearThreadToken
            {
                ~ClearThreadToken() { if (!::SetThreadToken(nullptr, nullptr)) std::terminate(); }
            } clear;

            Handle beforeToken;
            if (!::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &beforeToken.Value))
            {
                threadError = std::make_exception_ptr(std::runtime_error("Could not observe installed synthetic token"));
                return;
            }
            TOKEN_STATISTICS beforeStats{}; DWORD returned = 0;
            if (!::GetTokenInformation(beforeToken.Value, TokenStatistics, &beforeStats, sizeof(beforeStats), &returned))
            {
                threadError = std::make_exception_ptr(std::runtime_error("Could not query synthetic token identity"));
                return;
            }

            if (!SyntheticFileAccess(restrictedImpersonation.Value, FILE_READ_DATA) ||
                SyntheticFileAccess(restrictedImpersonation.Value, FILE_WRITE_DATA) ||
                SyntheticFileAccess(restrictedImpersonation.Value, WRITE_DAC) ||
                SyntheticFileAccess(restrictedImpersonation.Value, WRITE_OWNER))
            {
                threadError = std::make_exception_ptr(std::runtime_error(
                    "Synthetic volume-root ACL did not enforce read-only access"));
                return;
            }

            bool rejectedNotAssigned = false;
            try
            {
                NanaBox::HcsLayers::OverlayVolumePrivilege privilege;
            }
            catch (winrt::hresult_error const& error)
            {
                rejectedNotAssigned = error.code() == HRESULT_FROM_WIN32(ERROR_NOT_ALL_ASSIGNED);
            }
            catch (...) {}

            Handle afterToken;
            TOKEN_STATISTICS afterStats{};
            if (!rejectedNotAssigned ||
                !::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &afterToken.Value) ||
                !::GetTokenInformation(afterToken.Value, TokenStatistics, &afterStats, sizeof(afterStats), &returned) ||
                beforeStats.TokenId.LowPart != afterStats.TokenId.LowPart ||
                beforeStats.TokenId.HighPart != afterStats.TokenId.HighPart)
            {
                threadError = std::make_exception_ptr(std::runtime_error(
                    "Privilege rejection did not preserve the caller's thread impersonation token"));
                return;
            }
            checkedThread = true;
        });
        worker.join();
        if (threadError) std::rethrow_exception(threadError);
        Check(checkedThread, "Synthetic token rejection case did not complete");
        Check(ReadManageVolume(processToken.Value, manageVolume) == processBefore,
            "Process token privilege state changed while an existing thread token was used");
    }
}

int main()
{
    try
    {
        ControlledNotAllAssignedAndExistingImpersonationIsPreserved();
        std::cout << "HCS overlay privilege token and synthetic ACL checks passed (isolated thread token only).\n";
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << "HCS overlay privilege token test failed: " << error.what() << '\n';
        return 1;
    }
}
