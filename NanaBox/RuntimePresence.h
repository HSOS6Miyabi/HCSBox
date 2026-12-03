// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeStorageTrust.h"
#include "RuntimeBuildIdentity.h"
#include <Mile.Json.h>
#include <sddl.h>
#include <string>
#include <vector>
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Ole32.lib")

namespace NanaBox
{
// Discovery metadata only. A presence record never authorizes starting,
// changing or terminating a VM; mutations still need its retained owner.
class RuntimePresence
{
    static constexpr wchar_t Root[] = L"SOFTWARE\\NanaBox\\LiveRuntimes";
    struct Key
    {
        HKEY Value = nullptr;
        ~Key() { if (Value) ::RegCloseKey(Value); }
    };
    std::wstring Entry;
    static std::uint64_t Created(HANDLE process)
    {
        FILETIME c{}, e{}, k{}, u{};
        winrt::check_bool(::GetProcessTimes(process, &c, &e, &k, &u));
        return (static_cast<std::uint64_t>(c.dwHighDateTime) << 32) | c.dwLowDateTime;
    }
    static void Validate(HKEY key)
    {
        PSID owner = nullptr; PACL acl = nullptr; PSECURITY_DESCRIPTOR descriptor = nullptr;
        winrt::check_win32(::GetSecurityInfo(key, SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &acl, nullptr, &descriptor));
        struct Free { PSECURITY_DESCRIPTOR Value; ~Free() { ::LocalFree(Value); } } free{descriptor};
        auto trusted = [](PSID sid) { return sid && (::IsWellKnownSid(sid, WinLocalSystemSid) || ::IsWellKnownSid(sid, WinBuiltinAdministratorsSid)); };
        SECURITY_DESCRIPTOR_CONTROL control{}; DWORD revision = 0;
        winrt::check_bool(::GetSecurityDescriptorControl(descriptor, &control, &revision));
        if (!trusted(owner) || !acl || !::IsValidAcl(acl) || !(control & SE_DACL_PROTECTED))
            throw winrt::hresult_access_denied();
        for (DWORD i = 0; i < acl->AceCount; ++i)
        {
            void* raw = nullptr; winrt::check_bool(::GetAce(acl, i, &raw));
            auto header = static_cast<ACE_HEADER*>(raw);
            if (header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
            if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || !trusted(&static_cast<ACCESS_ALLOWED_ACE*>(raw)->SidStart))
                throw winrt::hresult_access_denied();
        }
    }
public:
    void Publish(std::wstring const& configuration, std::string const& name,
                 std::string const& runtimeId, std::string const& state) noexcept
    {
        try
        {
            if (configuration.empty() || runtimeId.empty() || name.empty() ||
                (state != "Running" && state != "Paused" && state != "Stopping")) return;
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:SYD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
            struct Free { PSECURITY_DESCRIPTOR Value; ~Free() { ::LocalFree(Value); } } free{descriptor};
            SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
            Key root;
            winrt::check_win32(::RegCreateKeyExW(HKEY_LOCAL_MACHINE, Root, 0, nullptr, 0,
                KEY_READ | KEY_WRITE | READ_CONTROL | KEY_WOW64_64KEY, &attributes, &root.Value, nullptr));
            Validate(root.Value);
            if (Entry.empty())
            {
                GUID id{}; winrt::check_hresult(::CoCreateGuid(&id));
                wchar_t text[40]{};
                if (!::StringFromGUID2(id, text, 40)) throw winrt::hresult_error(E_FAIL);
                Entry = text;
            }
            Key entry;
            winrt::check_win32(::RegCreateKeyExW(root.Value, Entry.c_str(), 0, nullptr, 0,
                KEY_READ | KEY_WRITE | READ_CONTROL, &attributes, &entry.Value, nullptr));
            Validate(entry.Value);
            auto body = nlohmann::json{{"Version", 1}, {"ProcessId", ::GetCurrentProcessId()},
                {"CreationTime", Created(::GetCurrentProcess())}, {"ConfigurationPath", winrt::to_string(std::filesystem::absolute(configuration).lexically_normal().wstring())},
                {"Name", name}, {"RuntimeId", runtimeId}, {"State", state},
                {"RuntimeBuildIdentity", RuntimeBuild::Current()}}.dump();
            if (body.size() > 128 * 1024) throw winrt::hresult_invalid_argument();
            // A single registry value publishes a coherent record.
            winrt::check_win32(::RegSetValueExW(entry.Value, L"Record", 0, REG_BINARY,
                reinterpret_cast<BYTE const*>(body.data()), static_cast<DWORD>(body.size())));
        }
        catch (...) {} // A discovery failure must not power off a running guest.
    }
    void Reset() noexcept
    {
        if (Entry.empty()) return;
        Key root;
        if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, Root, 0, KEY_READ | KEY_WRITE | READ_CONTROL | KEY_WOW64_64KEY, &root.Value) == ERROR_SUCCESS)
            try { Validate(root.Value); ::RegDeleteTreeW(root.Value, Entry.c_str()); } catch (...) {}
        Entry.clear();
    }
    ~RuntimePresence() { Reset(); }
    RuntimePresence() = default;
    RuntimePresence(RuntimePresence const&) = delete;
    RuntimePresence& operator=(RuntimePresence const&) = delete;
    static nlohmann::json Discover()
    {
        auto records = nlohmann::json::array();
        Key root;
        auto error = ::RegOpenKeyExW(HKEY_LOCAL_MACHINE, Root, 0, KEY_READ | READ_CONTROL | KEY_WOW64_64KEY, &root.Value);
        if (error == ERROR_FILE_NOT_FOUND) return records;
        winrt::check_win32(error); Validate(root.Value);
        for (DWORD index = 0; index < 8192; ++index)
        {
            wchar_t name[64]{}; DWORD length = 64;
            error = ::RegEnumKeyExW(root.Value, index, name, &length, nullptr, nullptr, nullptr, nullptr);
            if (error == ERROR_NO_MORE_ITEMS) break;
            if (error != ERROR_SUCCESS) continue;
            try
            {
                Key entry; winrt::check_win32(::RegOpenKeyExW(root.Value, name, 0, KEY_READ | READ_CONTROL, &entry.Value));
                Validate(entry.Value);
                DWORD type = 0, size = 0;
                winrt::check_win32(::RegQueryValueExW(entry.Value, L"Record", nullptr, &type, nullptr, &size));
                if (type != REG_BINARY || !size || size > 128 * 1024) continue;
                std::string body(size, '\0');
                winrt::check_win32(::RegQueryValueExW(entry.Value, L"Record", nullptr, &type, reinterpret_cast<BYTE*>(body.data()), &size));
                if (type != REG_BINARY || size != body.size()) continue;
                auto record = nlohmann::json::parse(body);
                if (record.at("Version") != 1 || (record.size() != 7 && record.size() != 8)) continue;
                auto pid = record.at("ProcessId").get<DWORD>();
                winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
                if (!process || ::WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT ||
                    Created(process.get()) != record.at("CreationTime").get<std::uint64_t>()) continue;
                std::wstring image(32768, L'\0'); DWORD imageSize = static_cast<DWORD>(image.size());
                winrt::check_bool(::QueryFullProcessImageNameW(process.get(), 0, image.data(), &imageSize)); image.resize(imageSize);
                if (::_wcsicmp(std::filesystem::path(image).filename().c_str(), L"NanaBox.exe")) continue;
                auto path = winrt::to_hstring(record.at("ConfigurationPath").get<std::string>());
                if (!std::filesystem::path(path.c_str()).is_absolute()) continue;
                auto state = record.at("State").get<std::string>();
                if (state != "Running" && state != "Paused" && state != "Stopping") continue;
                records.push_back(std::move(record));
            }
            catch (...) {} // Stale, malformed or unverifiable records are not live.
        }
        return records;
    }
};
} // namespace NanaBox
