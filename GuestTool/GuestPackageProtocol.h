#pragma once

#include "GuestPackageReceipt.h"
#include "GuestPackageUploadStatus.h"

// Serve serializes requests and calls Reap even while the listener is idle.
class GuestPackageProtocol
{
    struct Upload
    {
        std::string Id = Token();
        std::string Expected;
        std::size_t Size = 0;
        std::vector<unsigned char> Bytes;
        Mono::time_point Deadline = Mono::now() + SessionLifetime;
    };
    std::unique_ptr<Upload> Current;

    static std::string Platform()
    {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetNativeSystemInfo(&info);
        if (info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) return "windows-x64";
#elif defined(__x86_64__)
        return "linux-amd64";
#elif defined(__aarch64__)
        return "linux-arm64";
#endif
        return {};
    }

    static bool Privileged()
    {
#ifdef _WIN32
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
        alignas(TOKEN_USER) unsigned char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD size = 0;
        bool system = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size) &&
            IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, WinLocalSystemSid);
        CloseHandle(token);
        return system;
#else
        return geteuid() == 0;
#endif
    }

#ifdef _WIN32
    static const char* GuestPackageMaintenanceUnavailable()
    {
        return NanaBox::GuestToolMaintenanceShell::WindowsProbe{}.Reason;
    }
#endif

    static fs::path Root(bool create = true)
    {
#ifdef _WIN32
        wchar_t path[MAX_PATH]{};
        auto length = GetSystemDirectoryW(path, MAX_PATH);
        if (!length || length >= MAX_PATH) GuestFail("Cannot locate the system directory");
        auto root = fs::path(path) / "NanaBoxGuestMaintenance";
        // The parent is SYSTEM-controlled. Individual jobs additionally have
        // a non-inheriting SYSTEM-only ACL set at creation.
        if (create) fs::create_directory(root);
        auto attributes = GetFileAttributesW(root.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) GuestFail("Invalid guest maintenance root");
        return root;
#else
        (void)create;
        const fs::path path = "/var/lib/nanabox-gns";
        struct stat info{};
        if (lstat(path.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid || (info.st_mode & 0077))
            GuestFail("Guest service state directory must be private to root");
        return path;
#endif
    }

    static std::string ExecutableVersion()
    {
#ifdef _WIN32
        std::wstring path(32768, L'\0');
        auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size()) return {};
        path.resize(length);
        std::ifstream file(fs::path(path), std::ios::binary);
#else
        std::ifstream file("/proc/self/exe", std::ios::binary);
#endif
        Digest hash;
        std::vector<unsigned char> data(Chunk);
        while (file)
        {
            file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(Chunk));
            data.resize(static_cast<std::size_t>(file.gcount()));
            hash.Update(data);
        }
        if (file.bad() || !file.eof()) return {};
        return hash.Finish();
    }

    static std::string ReadMarker(fs::path const& file)
    {
        std::error_code error;
        if (!fs::is_regular_file(fs::symlink_status(file, error))) return {};
        std::ifstream stream(file, std::ios::binary);
        char bytes[64]{};
        stream.read(bytes, sizeof(bytes));
        return std::string(bytes, static_cast<std::size_t>(stream.gcount()));
    }

    static std::string LastResult(bool preparing)
    {
        // The owner marker survives service replacement and records the start
        // time independently of later writes by the detached worker.
        const auto now = fs::file_time_type::clock::now();
        auto latest = fs::file_time_type::min();
        std::string result;
        fs::path newest;
        std::vector<fs::path> completed;
        for (auto const& entry : fs::directory_iterator(Root()))
        {
            auto name = entry.path().filename().u8string();
            constexpr auto& prefix = u8"NanaBoxMaintenance-";
            constexpr auto offset = std::size(prefix) - 1;
            if (name.size() != offset + 32 || name.rfind(prefix, 0) != 0) continue;
            std::string id(name.begin() + offset, name.end());
            std::error_code error;
            if (!HexString(id, 32) || !fs::is_directory(entry.symlink_status(error))) continue;
#ifdef _WIN32
            if (GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) continue;
#endif
            auto marker = entry.path() / "owner";
            if (ReadMarker(marker) != "NanaBox.GuestPackage." + id) continue;
            auto started = fs::last_write_time(marker, error);
            if (error) continue;
            auto status = ReadMarker(entry.path() / "result.txt");
            if (status.empty() && started <= now && started > now - std::chrono::hours(1))
            {
                if (preparing) GuestFail("Guest package maintenance is already running");
                return "Pending";
            }
            if (status != "Success") status = "Failed";
            // Only reclaim known payloads inside our marked directory. Leave
            // logs and unknown files intact, including any installer output.
            if (preparing)
            {
                if (status == "Success") completed.push_back(entry.path());
                for (auto file : {"package.zip", "package.tar.gz", "maintain.ps1", "maintenance.py", "operation"})
                {
                    auto path = entry.path() / file;
                    if (fs::is_regular_file(fs::symlink_status(path, error))) fs::remove(path, error);
                }
            }
            if (started > now) started = fs::file_time_type::min();
            if (result.empty() || started > latest)
            {
                newest = entry.path();
                latest = started;
                result = status;
            }
        }
        for (auto const& directory : completed)
        {
            if (directory == newest) continue;
            std::error_code ignored;
            fs::remove(directory / "result.txt", ignored);
            fs::remove(directory / "receipt-v1", ignored);
            fs::remove(directory / "owner", ignored);
            fs::remove(directory, ignored); // Only succeeds for an empty directory.
        }
        return result;
    }

    static std::string Launch(Upload const* upload)
    {
        LastResult(true);
        auto id = Token();
        auto directory = Root() / ("NanaBoxMaintenance-" + id);
#ifdef _WIN32
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;SY)", SDDL_REVISION_1, &descriptor, nullptr))
            GuestFail("Cannot secure package staging");
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        auto created = CreateDirectoryW(directory.c_str(), &security);
        LocalFree(descriptor);
        if (!created) GuestFail("Cannot create package staging directory");
        const auto archive = directory / "package.zip";
#else
        if (mkdir(directory.c_str(), 0700)) GuestFail("Cannot create package staging directory");
        const auto archive = directory / "package.tar.gz";
#endif
        try
        {
            std::ofstream owner;
            owner.exceptions(std::ios::failbit | std::ios::badbit);
            owner.open(directory / "owner", std::ios::binary);
            owner << "NanaBox.GuestPackage." << id;
            owner.close();
            std::ofstream receipt;
            receipt.exceptions(std::ios::failbit | std::ios::badbit);
            receipt.open(directory / "receipt-v1", std::ios::binary);
            receipt << GuestPackageReceipt::Marker(id, upload ? "Upgrade" : "Uninstall");
            receipt.close();
            if (upload)
            {
                std::ofstream file;
                file.exceptions(std::ios::failbit | std::ios::badbit);
                file.open(archive, std::ios::binary);
                file.write(reinterpret_cast<char const*>(upload->Bytes.data()),
                    static_cast<std::streamsize>(upload->Size));
                file.close();
            }
            LaunchGuestPackageMaintenance(!upload, archive);
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove(archive, ignored);
            std::ofstream(directory / "result.txt", std::ios::binary) << "Failed";
            throw;
        }
        return id;
    }

    static Json ReadReceipt(Json const& settings)
    {
        Fields(settings, {"ReceiptId", "Operation"});
        auto id = settings.at("ReceiptId").get<std::string>();
        auto action = settings.at("Operation").get<std::string>();
        if (!GuestPackageReceipt::Valid(id, action))
            GuestFail("Invalid guest package receipt");
        std::string_view result = "Unknown";
        try
        {
            result = GuestPackageReceipt::Read(Root(false), id, action,
                [](fs::path const& path, bool directory)
                {
#ifdef _WIN32
                    const auto attributes = GetFileAttributesW(path.c_str());
                    return attributes != INVALID_FILE_ATTRIBUTES &&
                        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                        (bool(attributes & FILE_ATTRIBUTE_DIRECTORY) == directory);
#else
                    struct stat info{};
                    return lstat(path.c_str(), &info) == 0 && info.st_uid == 0 &&
                        !(info.st_mode & (directory ? 0077 : 0022)) &&
                        (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode));
#endif
                });
        }
        catch (std::exception const&) {}
        return {{"ReceiptId", id}, {"Operation", action}, {"Result", std::string(result)}};
    }

public:
    Json Information(bool parentSocket) const
    {
        auto platform = Platform();
        bool available = parentSocket && !platform.empty() && Privileged();
        std::string result, version, reason;
        if (!available) reason = "NotPrivileged";
        const bool uploadActive = available &&
            NanaBox::GuestPackageUploadActive(Current.get(),Mono::now());
        try
        {
            static const auto digest = ExecutableVersion();
            version = digest;
            if (uploadActive) reason = "Busy";
            else if (available)
            {
                result = LastResult(false);
#ifdef _WIN32
                if (auto missing = GuestPackageMaintenanceUnavailable()) reason = missing;
#else
                if (auto missing = GuestPackageMaintenanceQueryUnavailable()) reason = missing;
#endif
            }
        }
        catch (std::exception const&) { reason = "StateUnavailable"; }
        available = available && reason.empty();
        Json info={{"Installed", true}, {"Version", version}, {"Platform", platform},
            {"CanManage", available}, {"CannotManageReason", reason}, {"LastResult", result}};
        if(uploadActive)info["MaintenanceUploadActive"]=true;
#ifdef _WIN32
        // The read-only probe does not require PowerShell or upload admission.
        if (parentSocket && platform=="windows-x64" && Privileged())
        {
            info["NativeSetupStatusVersion"]=1;
            info["NativeSetupStatusMaxVersion"]=2;
        }
#endif
        return info;
    }

    void Reap()
    {
        if (Current && Mono::now() >= Current->Deadline) Current.reset();
    }

    Json Dispatch(std::string const& action, Json const& settings)
    {
        if (!Privileged() || Platform().empty()) GuestFail("Guest package management is unavailable");
        if (action == "Receipt") return ReadReceipt(settings);
#ifdef _WIN32
        if (action == "NativeSetupStatus")
        {
            using namespace NanaBox::GuestToolSetup;
            bool const withServiceAcl=settings.contains("Version");
            if (withServiceAcl) Fields(settings,{"Version"});
            else Fields(settings,{});
            if (withServiceAcl && (!settings.at("Version").is_number_integer() || settings.at("Version")!=2))
                GuestFail("Unsupported native setup status version");
            auto acl=ServiceAcl::Unverified;
            auto const registration=InspectDefaultRegistrationPair(withServiceAcl,acl);
            return RegistrationReadback<Json>(registration,withServiceAcl,acl);
        }
#endif
        Reap();
        if (action != "Abort")
            if (auto reason = GuestPackageMaintenanceUnavailable()) GuestFail(reason);
        if (action == "Begin" || action == "Uninstall")
        {
            if (Current) GuestFail("Guest package upload is already active");
            if (settings.at("Platform") != Platform()) GuestFail("Guest package platform mismatch");
            if (action == "Uninstall")
            {
                Fields(settings, {"Platform"});
                auto id = Launch(nullptr);
                return {{"Accepted", true}, {"ReceiptId", id}};
            }
            Fields(settings, {"Size", "Sha256", "Platform"});
            LastResult(true);
            auto upload = std::make_unique<Upload>();
            upload->Size = static_cast<std::size_t>(Integer(settings.at("Size"), 1, 32 * 1024 * 1024));
            upload->Expected = settings.at("Sha256").get<std::string>();
            if (!HexString(upload->Expected, 64)) GuestFail("Invalid guest package SHA-256");
            upload->Bytes.reserve(upload->Size);
            Current = std::move(upload);
            return {{"Token", Current->Id}};
        }

        if (!Current || settings.at("Token") != Current->Id) GuestFail("Invalid or expired package token");
        if (action == "Chunk")
        {
            Fields(settings, {"Token", "Offset", "Data"});
            auto& bytes = Current->Bytes;
            if (Integer(settings.at("Offset"), 0, Current->Size) != bytes.size())
                GuestFail("Unexpected guest package offset");
            auto data = Decode(settings.at("Data").get<std::string>());
            if (data.size() > Current->Size - bytes.size()) GuestFail("Guest package size exceeded");
            bytes.insert(bytes.end(), data.begin(), data.end());
            return {{"Offset", bytes.size()}};
        }

        Fields(settings, {"Token"});
        if (action == "Abort")
        {
            Current.reset();
            return {{"Aborted", true}};
        }
        if (action != "Commit") GuestFail("Unsupported guest package operation");
        auto upload = std::move(Current);
        if (upload->Bytes.size() != upload->Size) GuestFail("Incomplete guest package");
        Digest digest;
        digest.Update(upload->Bytes);
        if (digest.Finish() != upload->Expected) GuestFail("Guest package SHA-256 mismatch");
        auto id = Launch(upload.get());
        return {{"Accepted", true}, {"ReceiptId", id}};
    }
};
