// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeErrorDetail.h"
#include "CheckpointDiskConsolidation.h"
#include "HcsLayerVmReferenceClassification.h"
#include "HcsLayerVmPathRoot.h"
#include <Mile.Json.h>
#include <ShlObj.h>
#include <Shlwapi.h>
#pragma comment(lib, "shlwapi.lib")
#include <algorithm>
#include <cstring>
#include <memory>
#include <string_view>

namespace NanaBox::HcsLayers
{
// Permanent VM namespace exclusion, independent of catalog state and Store
// locks. This is NOT used by internal layer/mirror operations. Both locations
// are reserved even before a store exists, avoiding an enrollment/launch race.
class VmStorageScope
{
    struct Root { std::wstring Lexical, Physical; };
    std::vector<Root> Roots;
    std::vector<winrt::handle> Pins;
    static std::wstring Normalize(std::wstring text)
    {
        std::replace(text.begin(), text.end(), L'/', L'\\');
        text = std::filesystem::path(text).lexically_normal().wstring();
        // Also exclude Win32 trailing-dot/space and ADS aliases of a reserved
        // component, including planned paths whose final leaf does not exist.
        for (std::size_t start = 0; start < text.size(); )
        {
            auto end = text.find(L'\\', start); if (end == text.npos) end = text.size();
            auto colon = text.find(L':', start); if (colon == text.npos || colon > end) colon = end;
            auto trim = colon;
            while (trim > start && (text[trim - 1] == L'.' || text[trim - 1] == L' ')) --trim;
            if (trim != colon) { text.erase(trim, colon - trim); end -= colon - trim; }
            start = end + 1;
        }
        while (text.size() > 1 && text.back() == L'\\') text.pop_back();
        return text;
    }
    static bool Same(std::wstring const& a, std::wstring const& b)
    { return ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL; }
    static std::wstring Final(HANDLE file, DWORD volume)
    {
        std::vector<wchar_t> buffer(32768);
        auto count = ::GetFinalPathNameByHandleW(file, buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED | volume);
        if (!count)
        {
            auto error=::GetLastError();
            throw winrt::hresult_error(HRESULT_FROM_WIN32(error),
                winrt::hstring(L"VM storage namespace GetFinalPathNameByHandleW failed; volume mode="+std::to_wstring(volume)));
        }
        if (count >= buffer.size()) throw winrt::hresult_invalid_argument();
        return std::wstring(buffer.data(), count);
    }
    static std::wstring Absolute(std::wstring const& path, std::wstring const& directory)
    {
        if (path.empty() || path.size() > 32767 || path.find(L'\0') != path.npos) throw winrt::hresult_invalid_argument();
        auto value = std::filesystem::path(path);
        if (value.is_relative()) value = std::filesystem::path(directory) / value;
        // GetFullPathName resolves dot segments for lexical comparisons. Final
        // handle names below additionally resolve junction/short/device aliases.
        std::vector<wchar_t> buffer(32768);
        auto count = ::GetFullPathNameW(value.c_str(), static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
        if (!count) winrt::throw_last_error();
        if (count >= buffer.size()) throw winrt::hresult_invalid_argument();
        return std::filesystem::path(std::wstring(buffer.data(), count)).lexically_normal().wstring();
    }
    void Check(std::wstring const& path, bool physical, bool directory) const
    {
        for (auto const& root : Roots)
        {
            auto const& reserved = physical ? root.Physical : root.Lexical;
            if (Contains(reserved, path) || (directory && Contains(path, reserved)))
                throw winrt::hresult_error(E_ACCESSDENIED, L"The internal HCS layer store cannot be referenced by an ordinary VM.");
        }
    }
    void AddRoot(REFKNOWNFOLDERID id)
    {
        PWSTR raw = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw));
        struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{raw};
        auto parent = Absolute(raw, L".");
        winrt::handle pin(::CreateFileW(parent.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (pin.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        // Resolve the known folder, not a possibly hostile dedicated leaf
        // junction. Only its NanaBox.HcsLayers child is the reserved namespace.
        Roots.push_back({parent + L"\\NanaBox.HcsLayers", Final(pin.get(), VOLUME_NAME_NT) + L"\\NanaBox.HcsLayers"});
        Pins.push_back(std::move(pin));
    }
    void PinChain(std::filesystem::path current)
    {
        auto root=VmStorageFilesystemRoot(current.wstring());
        for (unsigned depth = 0; !current.empty(); ++depth)
        {
            if (depth >= 256) throw winrt::hresult_invalid_argument();
            winrt::handle pin(::CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (pin.get() == INVALID_HANDLE_VALUE)
            {
                auto error = ::GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                    {
                        try {winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
                        catch(...) {RuntimeErrors::Rethrow("Register","PinChain","CreateFileW");}
                    }
            }
            else
            {
                FILE_ATTRIBUTE_TAG_INFO tag{};
                if(!::GetFileInformationByHandleEx(pin.get(),FileAttributeTagInfo,&tag,sizeof(tag)))
                    {
                        auto error=::GetLastError();
                        try {winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
                        catch(...) {RuntimeErrors::Rethrow("Register","PinChain","GetFileInformationByHandleEx(FileAttributeTagInfo)");}
                    }
                if (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                {
                    // Pin the link object itself without write/delete sharing;
                    // following only its target would allow retargeting later.
                    winrt::handle link(::CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                    if (link.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
                    Pins.push_back(std::move(link));
                }
                Pins.push_back(std::move(pin));
            }
            auto parent=VmStorageFilesystemParent(current.wstring(),root);
            if(parent==current.wstring())break;
            current=std::move(parent);
        }
    }
    void HardLinks(std::wstring const& path, HANDLE file, std::wstring const& final)
    {
        FILE_STANDARD_INFO standard{};
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof(standard)));
        if (standard.DeletePending) throw winrt::hresult_access_denied();
        if (standard.Directory || standard.NumberOfLinks <= 1) return;
        FILE_ID_INFO before{}, after{};
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileIdInfo, &before, sizeof(before)));
        auto relative = Final(file, VOLUME_NAME_NONE);
        if (final.size() < relative.size() || !Same(final.substr(final.size() - relative.size()), relative))
            throw winrt::hresult_access_denied();
        auto volume = final.substr(0, final.size() - relative.size());
        std::vector<wchar_t> buffer(32768); DWORD capacity = static_cast<DWORD>(buffer.size());
        struct Search { HANDLE Value = INVALID_HANDLE_VALUE; ~Search() { if (Value != INVALID_HANDLE_VALUE) ::FindClose(Value); } } search;
        search.Value = ::FindFirstFileNameW(path.c_str(), 0, &capacity, buffer.data());
        if (search.Value == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        std::size_t count = 0;
        for (;;)
        {
            if (++count > 65536) throw winrt::hresult_invalid_argument();
            auto length = ::wcsnlen_s(buffer.data(), buffer.size());
            if (!length || length >= buffer.size() || buffer[0] != L'\\') throw winrt::hresult_access_denied();
            Check(Normalize(volume + std::wstring(buffer.data(), length)), true, false);
            capacity = static_cast<DWORD>(buffer.size());
            if (!::FindNextFileNameW(search.Value, &capacity, buffer.data()))
            {
                auto error = ::GetLastError(); if (error == ERROR_HANDLE_EOF) break;
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
        }
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileIdInfo, &after, sizeof(after)));
        FILE_STANDARD_INFO current{};
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileStandardInfo, &current, sizeof(current)));
        if (std::memcmp(&before, &after, sizeof(before)) || current.NumberOfLinks != standard.NumberOfLinks || count != standard.NumberOfLinks)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
    }
    static std::string Lower(std::string value)
    { for (auto& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return value; }
    static bool PathKey(std::string const& key) { return VmReferences::PathKey(key); }
    void Inspect(VmReferences::Reference const& reference, std::wstring const& directory)
    {
        auto const& key = reference.Key; bool diskObject = reference.VirtualDisk;
        auto text = reference.Text; if (text.empty()) return;
        if (text.find('\0') != text.npos) throw winrt::hresult_invalid_argument();
        auto wide = std::wstring(winrt::to_hstring(text)); auto lower = Lower(text);
        if (lower.rfind("file:", 0) == 0)
        {
            std::vector<wchar_t> local(32768); DWORD size = static_cast<DWORD>(local.size());
            winrt::check_hresult(::PathCreateFromUrlW(wide.c_str(), local.data(), &size, 0));
            wide = local.data(); text = winrt::to_string(wide); lower = Lower(text);
        }
        if (wide.rfind(L"\\Device\\", 0) == 0) wide = L"\\\\?\\GLOBALROOT" + wide;
        else if (wide.rfind(L"\\??\\", 0) == 0) wide = L"\\\\?\\" + wide.substr(4);
        lower = Lower(winrt::to_string(wide));
        // Named pipes and guest-only URI paths are not host filesystem
        // scopes. Host URI/device paths still resolve via their final handle.
        if (lower.rfind("\\\\.\\pipe\\", 0) == 0 || lower.rfind("\\\\?\\pipe\\", 0) == 0 || lower.find("://") != lower.npos) return;
        // Raw physical-drive admission remains the existing typed physical
        // disk policy. It is not a filesystem alias of the layer directory.
        auto physical = lower.rfind("\\\\.\\physicaldrive", 0) == 0 || lower.rfind("\\\\?\\physicaldrive", 0) == 0;
        if (physical)
        {
            auto number = lower.substr(17);
            if (!number.empty() && number.find_first_not_of("0123456789") == number.npos) return;
        }
        bool absolute = (wide.size() > 2 && wide[1] == L':') || (wide.size() > 1 && wide[0] == L'\\');
        bool diskSuffix = lower.ends_with(".vhd") || lower.ends_with(".vhdx") || lower.ends_with(".avhd") || lower.ends_with(".avhdx");
        std::wstring expanded;
        if (wide.find(L'%') != wide.npos)
        {
            std::vector<wchar_t> buffer(32768);
            auto length = ::ExpandEnvironmentStringsW(wide.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
            if (!length) winrt::throw_last_error();
            if (length > buffer.size()) throw winrt::hresult_invalid_argument();
            if (wide != buffer.data()) expanded = buffer.data();
        }
        if (absolute || PathKey(key) || diskSuffix || !expanded.empty())
        {
            // Pipe/firmware names such as COM1 and nonpath enum values are
            // ignored unless the native schema designates an actual Path.
            if (!absolute && !diskSuffix && (key == "filesystem" || key == "filesystemtype")) return;
            auto inspect = [&](std::wstring const& candidate)
            {
                auto path = Absolute(candidate, directory);
                if (diskSuffix || (diskObject && PathKey(key))) Disk(path);
                else Path(path, directory, Lower(key).find("directory") != std::string::npos || Lower(key).find("root") != std::string::npos);
            };
            inspect(wide);
            if (!expanded.empty()) inspect(expanded);
        }
    }

public:
    static bool Contains(std::wstring const& root, std::wstring const& path)
    {
        auto a = Normalize(root), b = Normalize(path);
        return Same(a, b) || (b.size() > a.size() && (b[a.size()] == L'\\' || b[a.size()] == L':') &&
            ::CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(a.size()), TRUE) == CSTR_EQUAL);
    }
    static bool IsVirtualMachineDocument(nlohmann::json const& document)
    {
        if (!document.is_object()) throw winrt::hresult_invalid_argument();
        for (auto const& [key, value] : document.items()) if (Lower(key) == "virtualmachine") return true;
        return false;
    }
    static std::wstring WorkingDirectory()
    {
        std::vector<wchar_t> buffer(32768); auto count = ::GetCurrentDirectoryW(static_cast<DWORD>(buffer.size()), buffer.data());
        if (!count) winrt::throw_last_error();
        if (count >= buffer.size()) throw winrt::hresult_invalid_argument();
        return std::wstring(buffer.data(), count);
    }
    VmStorageScope() { AddRoot(FOLDERID_ProgramData); AddRoot(FOLDERID_ProgramFiles); }
    void Path(std::wstring const& requested, std::wstring const& directory, bool exposeDirectory = false)
    {
        auto path = Absolute(requested, directory); Check(path, false, exposeDirectory);
        PinChain(std::filesystem::path(path));
        auto current = std::filesystem::path(path); auto root=VmStorageFilesystemRoot(path); std::vector<std::wstring> missing;
        for (;;)
        {
            winrt::handle pin(::CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
            if (pin.get() != INVALID_HANDLE_VALUE)
            {
                auto final = Final(pin.get(), VOLUME_NAME_NT);
                PinChain(std::filesystem::path(Final(pin.get(), VOLUME_NAME_DOS)));
                for (auto part = missing.rbegin(); part != missing.rend(); ++part)
                { if (!final.empty() && final.back() != L'\\') final += L'\\'; final += *part; }
                FILE_STANDARD_INFO info{};
                winrt::check_bool(::GetFileInformationByHandleEx(pin.get(), FileStandardInfo, &info, sizeof(info)));
                Check(final, true, exposeDirectory || (missing.empty() && info.Directory));
                if (missing.empty() && !info.Directory) HardLinks(path, pin.get(), final);
                Pins.push_back(std::move(pin)); return;
            }
            auto error = ::GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            auto parent = VmStorageFilesystemParent(current.wstring(),root);
            if (parent == current.wstring() || missing.size() >= 256) throw winrt::hresult_invalid_argument();
            auto leaf=current.wstring();
            while(leaf.size()>root.size()&&leaf.back()==L'\\')leaf.pop_back();
            missing.push_back(leaf.substr(leaf.find_last_of(L'\\')+1)); current = std::move(parent);
        }
    }
    void Disk(std::wstring path)
    {
        std::set<std::string> visited; winrt::guid expected{};
        for (unsigned depth = 0; ; ++depth)
        {
            if (depth >= 256) throw winrt::hresult_invalid_argument();
            Path(path, L".");
            auto attributes = ::GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                auto error = ::GetLastError();
                if (depth == 0 && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) return;
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
            auto disk = CheckpointConsolidation::Open(path);
            auto subtype = CheckpointConsolidation::Information(disk.get(), GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            auto identifier = winrt::guid(CheckpointConsolidation::Information(disk.get(), GET_VIRTUAL_DISK_INFO_IDENTIFIER).Identifier);
            if (expected != winrt::guid{} && expected != identifier)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            winrt::handle file(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
            if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            FILE_ID_INFO identity{};
            winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileIdInfo, &identity, sizeof(identity)));
            auto stamp = std::string(reinterpret_cast<char const*>(&identity), sizeof(identity));
            if (!visited.emplace(std::move(stamp)).second) throw winrt::hresult_invalid_argument();
            Pins.push_back(std::move(file));
            if (subtype == 2 || subtype == 3) { Pins.push_back(std::move(disk)); return; }
            if (subtype != 4) throw winrt::hresult_access_denied();
            expected = winrt::guid(CheckpointConsolidation::Information(disk.get(), GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            if (expected == winrt::guid{}) throw winrt::hresult_access_denied();
            path = CheckpointConsolidation::Parent(disk.get());
            Pins.push_back(std::move(disk));
        }
    }
    void Document(nlohmann::json const& document, std::wstring const& directory)
    {
        if (!document.is_object() || document.dump().size() > 4 * 1024 * 1024) throw winrt::hresult_invalid_argument();
        VmReferences::Visit(document, [&](VmReferences::Reference const& reference) { Inspect(reference, directory); });
    }
    std::vector<winrt::handle> TakePins() { return std::move(Pins); }
};
} // namespace NanaBox::HcsLayers
