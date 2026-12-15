#pragma once

#include <Windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <winhttp.h>
#include <Mile.Json.h>
#include "GuestSetupPlan.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")

inline std::filesystem::path FetchGuestPackage(std::string const& platform,
    std::string* verifiedMedia = nullptr)
{
    if (NanaBox::GuestPlatformIndex(platform) < 0) throw std::invalid_argument("Unsupported guest platform");
    if (NanaBox::GuestSetupMediaOnly(platform) && !verifiedMedia)
        throw std::invalid_argument("Windows ARM64 is supported only with the installer DVD.");

    using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Internet session(WinHttpOpen(L"NanaBox-Guest/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 10000, 15000, 15000, 30000))
        throw std::runtime_error("Cannot initialize guest download");

    std::function<std::string(const wchar_t*, const std::wstring&, size_t, bool)> get = [&](const wchar_t* host, std::wstring const& path, size_t limit, bool asset)
    {
        Internet connection(WinHttpConnect(session.get(), host,
            INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
        if (!connection) throw std::runtime_error("Cannot connect to GitHub");
        Internet request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(),
            nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES |
            WINHTTP_DISABLE_AUTHENTICATION;
        if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE,
            &disabled, sizeof(disabled)) ||
            !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.get(), nullptr))
            throw std::runtime_error("GitHub guest download failed");

        DWORD status = 0, length = sizeof(status);
        if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE |
            WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &length, nullptr))
            throw std::runtime_error("Missing GitHub HTTP status");
        std::string data;
        if (asset && (status == 302 || status == 307))
        {
            wchar_t location[8192]{};
            length = sizeof(location);
            const std::wstring prefix = L"https://release-assets.githubusercontent.com/";
            if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr,
                location, &length, nullptr) || std::wstring(location).find(prefix) != 0)
                throw std::runtime_error("Unexpected GitHub asset redirect");
            return get(L"release-assets.githubusercontent.com", location + prefix.size() - 1, limit, false);
        }
        if (status != 200)
            throw std::runtime_error("GitHub HTTP " + std::to_string(status));
        char buffer[32768];
        for (;;)
        {
            DWORD count = 0;
            if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count))
                throw std::runtime_error("Incomplete GitHub response");
            if (!count) break;
            if (count > limit - data.size())
                throw std::runtime_error("GitHub response exceeds size limit");
            data.append(buffer, count);
        }
        return data;
    };

    constexpr size_t maxBytes = 32u * 1024 * 1024;
    const auto releases = nlohmann::json::parse(get(L"api.github.com",
        L"/repos/HSOS6Miyabi/HCSBox/releases?per_page=100", maxBytes, false));
    const nlohmann::json* latest = nullptr;
    for (auto const& release : releases)
    {
        if (release.at("draft").get<bool>() || !release.at("published_at").is_string())
            continue;
        if (!latest || release.at("published_at") > latest->at("published_at"))
            latest = &release;
    }
    if (!latest) throw std::runtime_error("No public HCSBox release found");
    const auto tag = latest->at("tag_name").get<std::string>();
    if (tag.empty() || tag == "." || tag == ".." ||
        tag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_+") != std::string::npos)
        throw std::runtime_error("Invalid HCSBox release tag");

    auto name = NanaBox::GuestPackageAsset(platform, verifiedMedia != nullptr, latest->at("assets"));
    for (auto const& asset : latest->at("assets"))
    {
        if (asset.at("name") != name) continue;
        auto size = asset.at("size").get<uint64_t>();
        auto digest = asset.at("digest").get<std::string>();
        if (!size || size > maxBytes || digest.size() != 71 || digest.find("sha256:") != 0)
            throw std::runtime_error("Invalid guest package metadata");
        auto path = "/HSOS6Miyabi/HCSBox/releases/download/" + tag + "/" + name;
        auto data = get(L"github.com", std::wstring(path.begin(), path.end()), size, true);
        BYTE hash[32]{};
        if (data.size() != size || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
            reinterpret_cast<PUCHAR>(data.data()), static_cast<ULONG>(size), hash, sizeof(hash)) < 0)
            throw std::runtime_error("Cannot verify guest package");
        std::string actual = "sha256:";
        constexpr char hex[] = "0123456789abcdef";
        for (BYTE b : hash)
        {
            actual += hex[b >> 4];
            actual += hex[b & 15];
        }
        if (actual != digest) throw std::runtime_error("Guest package SHA-256 mismatch");

        wchar_t windows[MAX_PATH]{}, id[40]{};
        GUID guid{};
        UINT length = GetSystemWindowsDirectoryW(windows, MAX_PATH);
        if (!length || length >= MAX_PATH || FAILED(CoCreateGuid(&guid)) ||
            !StringFromGUID2(guid, id, 40))
            throw std::runtime_error("Cannot select guest staging path");
        auto dir = std::filesystem::path(windows) / L"Temp" / (std::wstring(L"NanaBox-") + id);
        auto file = dir / name;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1,
            &descriptor, nullptr))
            throw std::runtime_error("Cannot initialize guest staging permissions");
        std::unique_ptr<void, decltype(&LocalFree)> cleanup(descriptor, LocalFree);
        SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE };
        if (!CreateDirectoryW(dir.c_str(), &security))
            throw std::runtime_error("Cannot create guest staging directory");
        HANDLE output = CreateFileW(file.c_str(), GENERIC_WRITE, 0, &security,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        bool ok = output != INVALID_HANDLE_VALUE &&
            WriteFile(output, data.data(), static_cast<DWORD>(size), &written, nullptr) &&
            written == size;
        if (output != INVALID_HANDLE_VALUE && !CloseHandle(output)) ok = false;
        if (!ok)
        {
            if (output != INVALID_HANDLE_VALUE) DeleteFileW(file.c_str());
            RemoveDirectoryW(dir.c_str());
            throw std::runtime_error("Cannot stage guest package");
        }
        // Hand off the exact bytes hashed above. The ISO builder does not
        // reopen the staging path when selecting an executable to put on a DVD.
        if (verifiedMedia) *verifiedMedia = std::move(data);
        return file;
    }
    throw std::runtime_error("Latest HCSBox release lacks " + name);
}
