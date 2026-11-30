// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactFile.h"
#include "HostCompute.h"
#include <ShlObj.h>

namespace NanaBox
{
// A disconnected device gets its own private switch, with no host port or
// uplink. The protected creation record is authority; a display name alone
// never permits reusing or deleting an existing network.
class DisconnectedNetworkStore
{
    using Json = nlohmann::json;
    struct TextTraits
    {
        using type = PWSTR;
        static void close(type value) noexcept { ::CoTaskMemFree(value); }
        static constexpr type invalid() noexcept { return nullptr; }
    };
    using NativeText = winrt::handle_type<TextTraits>;
    std::filesystem::path Root, Record;
    std::vector<winrt::handle> Ancestors;
    winrt::handle RootPin, Lock;
    std::string Endpoint;
    bool Present = false;
    static std::filesystem::path KnownRoot(REFKNOWNFOLDERID folder)
    {
        PWSTR raw = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(folder, KF_FLAG_DEFAULT, nullptr, &raw));
        struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{raw};
        return std::filesystem::path(raw) / L"NanaBox.DisconnectedAdapters";
    }
    static bool Exists(std::filesystem::path const& path)
    {
        if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        auto error = ::GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    static std::string Canonical(std::string const& id)
    {
        auto value = winrt::guid(id);
        if (value == winrt::guid{}) throw winrt::hresult_invalid_argument(L"A nonzero adapter identity is required.");
        return winrt::to_string(winrt::to_hstring(value));
    }
    Json Read() const
    {
        auto attributes = ::GetFileAttributesW(Record.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            if (::GetLastError() == ERROR_FILE_NOT_FOUND) return nullptr;
            winrt::throw_last_error();
        }
        auto value = Json::parse(RuntimeStorage::ReadProtectedText(Record, 8192));
        if (!value.is_object() || value.size() != 6 || value.at("Version") != 1 ||
            value.at("EndpointId") != Endpoint || value.at("Owner").get<std::string>().empty() ||
            value.at("Name") != "NanaBox.Disconnected." + Endpoint ||
            (value.at("Phase") != "Creating" && value.at("Phase") != "Created"))
            throw winrt::hresult_access_denied(L"Invalid disconnected adapter creation record.");
        (void)Canonical(value.at("NetworkId").get<std::string>());
        return value;
    }
    void Write(Json const& value)
    {
        GUID nonce{}; winrt::check_hresult(::CoCreateGuid(&nonce));
        auto temporary = Root / (L"pending-" + std::wstring(winrt::to_hstring(nonce).c_str()));
        CheckpointArtifacts::CreationSecurity security;
        try
        {
            {
                winrt::handle file(::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &security.Attributes,
                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
                if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
                auto text = value.dump();
                if (text.size() > 8192) throw winrt::hresult_invalid_argument(L"Disconnected adapter metadata is too large.");
                DWORD done = 0;
                while (done < text.size())
                {
                    DWORD count = 0;
                    winrt::check_bool(::WriteFile(file.get(), text.data() + done,
                        static_cast<DWORD>(text.size() - done), &count, nullptr));
                    if (!count) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
                    done += count;
                }
                winrt::check_bool(::FlushFileBuffers(file.get()));
            }
            winrt::check_bool(::MoveFileExW(temporary.c_str(), Record.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        }
        catch (...) { ::DeleteFileW(temporary.c_str()); throw; }
    }
    static void ValidateNetwork(Json const& record)
    {
        auto network = QueryHostNetwork(winrt::guid(record.at("NetworkId").get<std::string>()));
        if (network.Type != L"Private" || winrt::to_string(network.Name) != record.at("Name").get<std::string>())
            throw winrt::hresult_access_denied(L"The retained network does not match its private creation record.");
    }
    static void RequireEmpty(winrt::guid const& network)
    {
        NativeText ids, error;
        winrt::check_hresult(::HcnEnumerateEndpoints(nullptr, ids.put(), error.put()));
        if (!ids) throw winrt::hresult_error(E_UNEXPECTED);
        auto list = Json::parse(winrt::to_string(winrt::hstring(ids.get())));
        if (!list.is_array() || list.size() > 65536) throw winrt::hresult_invalid_argument();
        for (auto const& entry : list)
        {
            HcnEndpoint endpoint;
            auto status = ::HcnOpenEndpoint(winrt::guid(entry.get<std::string>()), endpoint.put(), error.put());
            if (status == HCN_E_ENDPOINT_NOT_FOUND) continue;
            winrt::check_hresult(status);
            auto data = Json::parse(winrt::to_string(HcnQueryEndpointProperties(endpoint)));
            auto parent = data.value("HostComputeNetwork", data.value("VirtualNetwork", std::string()));
            if (parent.empty()) throw winrt::hresult_error(E_UNEXPECTED, L"Cannot verify an endpoint network.");
            if (winrt::guid(parent) == network)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The isolated adapter network is occupied.");
        }
    }
public:
    explicit DisconnectedNetworkStore(std::string const& endpoint, bool create)
        : Endpoint(Canonical(endpoint))
    {
        auto preferred = KnownRoot(FOLDERID_ProgramData), fallback = KnownRoot(FOLDERID_ProgramFiles);
        bool preferredExists = Exists(preferred), fallbackExists = Exists(fallback);
        if (preferredExists && fallbackExists)
            throw winrt::hresult_access_denied(L"Two disconnected adapter stores exist; resolve their ownership explicitly.");
        if (!create && !preferredExists && !fallbackExists) return;
        // Never abandon or migrate an existing ownership record. An unsafe
        // existing store remains an error. For a new store only, use a protected
        // machine folder when ProgramData itself permits untrusted replacement.
        Root = fallbackExists ? fallback : preferred;
        try { Ancestors = CheckpointArtifacts::PinAncestors(Root); }
        catch (winrt::hresult_error const& error)
        {
            if (preferredExists || fallbackExists || error.code() != E_ACCESSDENIED) throw;
            Root = fallback;
            Ancestors = CheckpointArtifacts::PinAncestors(Root);
        }
        CheckpointArtifacts::CreationSecurity security;
        if (create && !::CreateDirectoryW(Root.c_str(), &security.Attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
            winrt::throw_last_error();
        RootPin = RuntimeStorage::RequireProtectedStorage(Root);
        FILE_STANDARD_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(RootPin.get(), FileStandardInfo, &info, sizeof(info)));
        if (!info.Directory) throw winrt::hresult_access_denied();
        Record = Root / (std::wstring(winrt::to_hstring(Endpoint).c_str()) + L".json");
        auto lockPath = Root / (std::wstring(winrt::to_hstring(Endpoint).c_str()) + L".lock");
        Lock.attach(::CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL, 0,
            &security.Attributes, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (Lock.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(Lock.get());
        (void)CheckpointArtifacts::Inspect(Lock.get());
        Present = true;
    }
    winrt::guid Ensure(std::string const& owner)
    {
        if (!Present || owner.empty()) throw winrt::hresult_invalid_argument();
        auto record = Read();
        if (!record.is_null())
        {
            if (record.at("Owner") != owner) throw winrt::hresult_access_denied(L"The retained adapter belongs to another VM.");
            try
            {
                ValidateNetwork(record);
                auto id = winrt::guid(record.at("NetworkId").get<std::string>());
                RequireEmpty(id); return id;
            }
            catch (winrt::hresult_error const& error) { if (error.code() != HCN_E_NETWORK_NOT_FOUND) throw; }
        }
        GUID network{};
        if (record.is_null()) winrt::check_hresult(::CoCreateGuid(&network));
        else network = winrt::guid(record.at("NetworkId").get<std::string>());
        record = {{"Version", 1}, {"EndpointId", Endpoint}, {"Owner", owner},
            {"NetworkId", Canonical(winrt::to_string(winrt::to_hstring(network)))},
            {"Name", "NanaBox.Disconnected." + Endpoint}, {"Phase", "Creating"}};
        Write(record); // Recovery knows the exact generated ID before HCN changes.
        auto request = Json{{"Id", record.at("NetworkId")}, {"Name", record.at("Name")}};
        (void)RunHostManagement(L"DisconnectedNetworkCreate", winrt::to_hstring(request.dump()));
        ValidateNetwork(record);
        record["Phase"] = "Created"; Write(record);
        return winrt::guid(network);
    }
    // Called only after detaching/deleting the owned endpoint. Any remaining
    // endpoint, including an unexpected peer, prevents deleting its network.
    void Release(std::string const& owner)
    {
        if (!Present) return;
        auto record = Read(); if (record.is_null()) return;
        if (record.at("Owner") != owner) throw winrt::hresult_access_denied();
        auto id = winrt::guid(record.at("NetworkId").get<std::string>());
        bool exists = true;
        try { ValidateNetwork(record); }
        catch (winrt::hresult_error const& error) { if (error.code() != HCN_E_NETWORK_NOT_FOUND) throw; exists = false; }
        if (exists)
        {
            NativeText ids, error;
            winrt::check_hresult(::HcnEnumerateEndpoints(nullptr, ids.put(), error.put()));
            if (!ids) throw winrt::hresult_error(E_UNEXPECTED);
            auto list = Json::parse(winrt::to_string(winrt::hstring(ids.get())));
            if (!list.is_array() || list.size() > 65536) throw winrt::hresult_invalid_argument();
            for (auto const& entry : list)
            {
                HcnEndpoint endpoint;
                auto status = ::HcnOpenEndpoint(winrt::guid(entry.get<std::string>()), endpoint.put(), error.put());
                if (status == HCN_E_ENDPOINT_NOT_FOUND) continue;
                winrt::check_hresult(status);
                auto data = Json::parse(winrt::to_string(HcnQueryEndpointProperties(endpoint)));
                auto parent = data.value("HostComputeNetwork", data.value("VirtualNetwork", std::string()));
                if (parent.empty()) throw winrt::hresult_error(E_UNEXPECTED, L"Cannot verify an endpoint network during cleanup.");
                if (winrt::guid(parent) == id) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"The disconnected adapter network still has endpoints.");
            }
            winrt::check_hresult(::HcnDeleteNetwork(id, error.put()));
        }
        (void)RuntimeStorage::RequireProtectedStorage(Record);
        winrt::check_bool(::DeleteFileW(Record.c_str()));
    }
};
}
