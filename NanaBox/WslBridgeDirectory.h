// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactFile.h"
#include <ShlObj.h>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace NanaBox::WslBridge
{
using Path = std::filesystem::path;
enum class Source { Automatic, InstalledWsl, SystemInbox };
struct Selection
{
    Path Directory;
    Source RuntimeSource;
    std::string Diagnostic;
};
struct Evidence
{
    std::filesystem::path Canonical;
    std::vector<unsigned char> Header;
    bool Trusted = false;
};
struct Access
{
    std::function<bool(std::filesystem::path const &)> Exists;
    std::function<void(std::filesystem::path const &)> PinRoot;
    std::function<Evidence(std::filesystem::path const &)> InspectAndPin;
};
inline Selection ResolveDirectory(Path const &installed, Path const &system,
    std::string const &architecture, Access const &access, Source preference = Source::Automatic)
{
    if (!installed.is_absolute() || !system.is_absolute() || !access.Exists || !access.PinRoot ||
        !access.InspectAndPin || (architecture != "amd64" && architecture != "arm64"))
        throw winrt::hresult_invalid_argument();
    auto complete = [&](std::filesystem::path const &root) {
        bool found = true;
        for (auto name : {L"libd3d12.so", L"libd3d12core.so", L"libdxcore.so"})
            if (!access.Exists(root / name)) found = false;
        return found;
    };
    auto useInstalled = preference != Source::SystemInbox && complete(installed);
    if (preference == Source::InstalledWsl && !useInstalled)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"Installed WSL bridge directory is incomplete.");
    auto selected = useInstalled ? installed : system;
    if (!useInstalled && !complete(system))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                                  L"The host has no complete DirectX GPU-PV Linux runtime.");
    access.PinRoot(selected);
    for (auto name : {L"libd3d12.so", L"libd3d12core.so", L"libdxcore.so"})
    {
        auto path = selected / name;
        auto evidence = access.InspectAndPin(path);
        if (!evidence.Trusted || ::_wcsicmp(evidence.Canonical.c_str(), path.lexically_normal().c_str()))
            throw winrt::hresult_access_denied(L"A selected GPU runtime resolves outside its coherent protected source.");
        auto const &header = evidence.Header;
        if (header.size() < 20 || header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' ||
            header[3] != 'F' || header[4] != 2 || header[5] != 1)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT),
                L"The selected WSL bridge directory contains an invalid or wrong-architecture ELF library.");
        auto machine = static_cast<unsigned>(header[18]) | (static_cast<unsigned>(header[19]) << 8);
        if (architecture == "amd64" ? machine != 62 : machine != 183)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT),
                L"The selected WSL bridge directory contains an invalid or wrong-architecture ELF library.");
    }
    return {selected, useInstalled ? Source::InstalledWsl : Source::SystemInbox,
        useInstalled ? "InstalledWsl: complete protected bridge directory" :
        (preference == Source::SystemInbox ? "SystemInbox: explicitly selected complete protected bridge directory" :
        "SystemInbox: fallback because installed WSL bridge directory is incomplete or absent")};
}
inline std::wstring Final(HANDLE handle)
    {
        DWORD count = ::GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!count || count > 32767)
            winrt::throw_last_error();
        std::wstring result(count, L'\0');
        auto length = ::GetFinalPathNameByHandleW(handle, result.data(), count, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!length || length >= count)
            winrt::throw_last_error();
        result.resize(length);
        if (result.rfind(L"\\\\?\\", 0) == 0)
            result.erase(0, 4);
        if (result.size() < 4 || result[1] != L':' || result[2] != L'\\')
            throw winrt::hresult_access_denied();
        return result;
    }
inline void TrustedSource(HANDLE file)
    {
        PSID owner = nullptr;
        PACL acl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        winrt::check_win32(::GetSecurityInfo(file, SE_FILE_OBJECT,
                                             OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                                             &acl, nullptr, &descriptor));
        struct Cleanup
        {
            PSECURITY_DESCRIPTOR Value;
            ~Cleanup()
            {
                ::LocalFree(Value);
            }
        } cleanup{descriptor};
        PSID installer = nullptr;
        winrt::check_bool(
            ::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &installer));
        struct Sid
        {
            PSID Value;
            ~Sid()
            {
                ::LocalFree(Value);
            }
        } sid{installer};
        auto trusted = [&](PSID value) {
            return value && (::IsWellKnownSid(value, WinLocalSystemSid) ||
                             ::IsWellKnownSid(value, WinBuiltinAdministratorsSid) || ::EqualSid(value, installer));
        };
        if (!trusted(owner) || !acl || !::IsValidAcl(acl))
            throw winrt::hresult_access_denied(L"An installed GPU source is not protected OS storage.");
        for (DWORD index = 0; index < acl->AceCount; ++index)
        {
            void *raw = nullptr;
            winrt::check_bool(::GetAce(acl, index, &raw));
            auto header = static_cast<ACE_HEADER *>(raw);
            if ((header->AceFlags & INHERIT_ONLY_ACE) || header->AceType == ACCESS_DENIED_ACE_TYPE)
                continue;
            if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
                throw winrt::hresult_access_denied();
            auto allowed = static_cast<ACCESS_ALLOWED_ACE *>(raw);
            auto mask = allowed->Mask;
            GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            ::MapGenericMask(&mask, &mapping);
            if ((mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | DELETE |
                         WRITE_DAC | WRITE_OWNER)) &&
                !trusted(&allowed->SidStart))
                throw winrt::hresult_access_denied(L"An installed GPU source permits untrusted modification.");
        }
    }
// Sharing the whole WSL library directory also exposes newly packaged libraries.
// Validate every entry's ACL/canonical path and reject reparse points, instead of
// extending the bridge-trio architecture gate to unrelated payloads.
inline void RequireTrustedShareDirectory(Path const &root, std::vector<winrt::handle> &pins)
{
    auto inspect = [&](Path const &path) {
        winrt::handle file(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_ATTRIBUTE_TAG_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &info, sizeof(info)));
        if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            ::_wcsicmp(Final(file.get()).c_str(), path.lexically_normal().c_str()))
            throw winrt::hresult_access_denied(L"A shared WSL library entry redirects outside protected storage.");
        TrustedSource(file.get());
        pins.push_back(std::move(file));
    };
    inspect(root);
    std::size_t count = 0;
    for (auto const &entry : std::filesystem::recursive_directory_iterator(root))
    {
        if (++count > 4096)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW), L"The shared WSL library tree is too large.");
        inspect(entry.path());
    }
}
// Shared bounded native inspection; this does not copy or enumerate driver packages.
inline Selection ResolveInstalledDirectory(Path const &system, std::string const &architecture,
    std::vector<winrt::handle> &pins, Source preference = Source::Automatic)
{
    PWSTR programFiles = nullptr;
    winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &programFiles));
    struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{programFiles};
    auto installed = Path(programFiles) / L"WSL" / L"lib";
        Access access;
        access.Exists = [](Path const &path) {
            auto attributes = ::GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                auto error = ::GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) throw winrt::hresult_access_denied();
            return true;
        };
        access.PinRoot = [&](Path const &root) {
            auto parents = CheckpointArtifacts::PinAncestors(root / L"runtime-pin");
            for (auto &parent : parents) pins.push_back(std::move(parent));
        };
        access.InspectAndPin = [&](Path const &path) {
            // Retain read-only pins with no write/delete sharing through manifest publication.
            winrt::handle file(::CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
            if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            TrustedSource(file.get());
            Evidence evidence;
            evidence.Trusted = true;
            evidence.Canonical = Final(file.get());
            evidence.Header.resize(20);
            DWORD read = 0;
            winrt::check_bool(::ReadFile(file.get(), evidence.Header.data(),
                static_cast<DWORD>(evidence.Header.size()), &read, nullptr));
            evidence.Header.resize(read);
            pins.push_back(std::move(file));
            return evidence;
        };
    return ResolveDirectory(installed, system, architecture, access, preference);
}
} // namespace NanaBox::WslBridge
