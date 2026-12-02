// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GpuGuestEnvironment.h"
#include "CheckpointArtifactFile.h"
#include "GpuDriverDeploymentPlan.h"
#include "GpuLinuxElfMetadata.h"
#include "RuntimeStorageTrust.h"
#include <ShlObj.h>
#include <algorithm>
#include <bcrypt.h>
#include <functional>
#pragma comment(lib, "bcrypt.lib")

namespace NanaBox::GpuDeployment
{
// Share the inventory parser while retaining the export architecture diagnostic.
inline bool IsExportableLinuxElf(std::uint64_t size, std::string const &architecture,
    std::function<std::vector<unsigned char>(std::uint64_t, std::size_t)> const &read)
{
    auto header = read(0, static_cast<std::size_t>((std::min)(size, std::uint64_t(20))));
    if (header.size() != 20 || header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F')
        return false;
    auto machine = architecture == "amd64" ? 62u : 183u;
    auto actualMachine = static_cast<unsigned>(header[18]) | (static_cast<unsigned>(header[19]) << 8);
    if (header[4] != 2 || header[5] != 1)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT),
                                   L"A Linux GPU library has the wrong target architecture.");
    // Classify non-loadable firmware/object payloads before applying the host
    // architecture policy. NVIDIA GSP firmware is a RISC-V ET_REL object.
    if (!InspectLinuxElf(size, actualMachine, read).Elf) return false;
    if (actualMachine != machine)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT),
                                   L"A Linux GPU library has the wrong target architecture.");
    return true;
}
class DriverPackageExporter
{
    using Path = std::filesystem::path;
    struct Descriptor
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        Descriptor()
        {
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &Value, nullptr));
        }
        ~Descriptor()
        {
            ::LocalFree(Value);
        }
        SECURITY_ATTRIBUTES Attributes()
        {
            return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE};
        }
    } Security;
    struct Digest
    {
        BCRYPT_ALG_HANDLE Algorithm = nullptr;
        BCRYPT_HASH_HANDLE Hash = nullptr;
        std::vector<UCHAR> Object;
        Digest()
        {
            winrt::check_hresult(
                HRESULT_FROM_NT(::BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)));
            try
            {
                DWORD length = 0, returned = 0;
                winrt::check_hresult(HRESULT_FROM_NT(::BCryptGetProperty(
                    Algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length), sizeof(length), &returned, 0)));
                if (length > 1024 * 1024)
                    throw winrt::hresult_error(E_UNEXPECTED);
                Object.resize(length);
                winrt::check_hresult(
                    HRESULT_FROM_NT(::BCryptCreateHash(Algorithm, &Hash, Object.data(), length, nullptr, 0, 0)));
            }
            catch (...)
            {
                ::BCryptCloseAlgorithmProvider(Algorithm, 0);
                Algorithm = nullptr;
                throw;
            }
        }
        ~Digest()
        {
            if (Hash)
                ::BCryptDestroyHash(Hash);
            if (Algorithm)
                ::BCryptCloseAlgorithmProvider(Algorithm, 0);
        }
        void Add(BYTE *data, DWORD size)
        {
            winrt::check_hresult(HRESULT_FROM_NT(::BCryptHashData(Hash, data, size, 0)));
        }
        std::string Finish()
        {
            UCHAR bytes[32]{};
            winrt::check_hresult(HRESULT_FROM_NT(::BCryptFinishHash(Hash, bytes, sizeof(bytes), 0)));
            std::string result;
            for (auto byte : bytes)
            {
                result += "0123456789abcdef"[byte >> 4];
                result += "0123456789abcdef"[byte & 15];
            }
            return result;
        }
    };
    DriverPlan Plan;
    Path Output;
    std::vector<winrt::handle> Pins;
    std::set<std::string> Names;
    std::set<std::wstring> Directories;
    std::uint64_t Total = 0;
    std::vector<BYTE> Buffer = std::vector<BYTE>(1024 * 1024);
    std::function<void()> BeforeManifest;
    static std::wstring Final(HANDLE handle)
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
    static bool Same(FILE_BASIC_INFO const &first, FILE_BASIC_INFO const &second)
    {
        return first.CreationTime.QuadPart == second.CreationTime.QuadPart &&
               first.LastWriteTime.QuadPart == second.LastWriteTime.QuadPart &&
               first.ChangeTime.QuadPart == second.ChangeTime.QuadPart && first.FileAttributes == second.FileAttributes;
    }
    void Directory(Path const &path)
    {
        auto key = Wddm::Fold(path.wstring());
        if (Directories.count(key))
            return;
        if (Directories.size() >= 4096)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        auto attributes = Security.Attributes();
        if (!::CreateDirectoryW(path.c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
            winrt::throw_last_error();
        Pins.emplace_back(RuntimeStorage::RequireProtectedStorage(path));
        Directories.emplace(std::move(key));
    }
    static void TrustedSource(HANDLE file)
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
    static bool BridgeName(Path const &path)
    {
        auto name = Fold(winrt::to_string(path.filename().wstring()));
        return name == "libd3d12.so" || name == "libd3d12core.so" || name == "libdxcore.so";
    }
    // WSL packages these bridge libraries together; never merge bridge roots.
    // https://github.com/microsoft/WSL/blob/master/UserConfig.cmake.sample
    void SelectLinuxRuntime()
    {
        if (Plan.Package.Target != "Linux") return;
        auto inbox = std::find_if(Plan.Roots.begin(), Plan.Roots.end(), [](auto const &root) {
            return root.Role == "LinuxLibrary" && root.Destination == "linux/lib";
        });
        if (inbox == Plan.Roots.end() || Plan.RuntimeSource != LinuxRuntimeSource::Automatic)
            throw winrt::hresult_invalid_argument();
        auto system = inbox->Path;
        PWSTR programFiles = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &programFiles));
        struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{programFiles};
        auto installed = Path(programFiles) / L"WSL" / L"lib";
        LinuxRuntimeAccess access;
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
            for (auto &parent : parents) Pins.push_back(std::move(parent));
        };
        access.InspectAndPin = [&](Path const &path) {
            // Retain read-only pins with no write/delete sharing through manifest publication.
            winrt::handle file(::CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
            if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            TrustedSource(file.get());
            LinuxRuntimeEvidence evidence;
            evidence.Trusted = true;
            evidence.Canonical = Final(file.get());
            evidence.Header.resize(20);
            DWORD read = 0;
            winrt::check_bool(::ReadFile(file.get(), evidence.Header.data(),
                static_cast<DWORD>(evidence.Header.size()), &read, nullptr));
            evidence.Header.resize(read);
            Pins.push_back(std::move(file));
            return evidence;
        };
        SelectLinuxRuntimeSources(Plan, installed, system, access);
    }

    void Parents(std::string const &relative)
    {
        Path current = Output;
        auto path = Path(winrt::to_hstring(relative).c_str()).parent_path();
        for (auto const &component : path)
        {
            current /= component;
            Directory(current);
        }
    }
    bool AllowedSource(std::wstring const &source) const
    {
        for (auto const &root : Plan.Roots)
        {
            auto path = root.Path.lexically_normal().wstring();
            if (!::_wcsicmp(source.c_str(), path.c_str()) || CheckpointArtifacts::Below(source, path))
                return true;
        }
        return false;
    }
    bool Copy(Path const &path, std::string relative, std::string role, bool elfOnly)
    {
        if (!Relative(relative))
            throw winrt::hresult_invalid_argument();
        auto originalParents = CheckpointArtifacts::PinAncestors(path);
        // Follow a trusted OS library alias once, then retain the actual
        // target handle. Its resolved target must remain in selected roots.
        winrt::handle source(::CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (source.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        auto canonical = Final(source.get());
        TrustedSource(source.get());
        if (!AllowedSource(canonical))
            throw winrt::hresult_access_denied(L"A driver alias resolves outside the selected installed packages.");
        auto actualParents = CheckpointArtifacts::PinAncestors(Path(canonical));
        FILE_STANDARD_INFO standard{};
        FILE_BASIC_INFO before{};
        winrt::check_bool(::GetFileInformationByHandleEx(source.get(), FileStandardInfo, &standard, sizeof(standard)));
        winrt::check_bool(::GetFileInformationByHandleEx(source.get(), FileBasicInfo, &before, sizeof(before)));
        if (::GetFileType(source.get()) != FILE_TYPE_DISK || standard.Directory || standard.EndOfFile.QuadPart < 0 ||
            static_cast<std::uint64_t>(standard.EndOfFile.QuadPart) > 2ull * 1024 * 1024 * 1024 ||
            (before.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw winrt::hresult_access_denied();
        if (elfOnly)
        {
            auto read = [&](std::uint64_t offset, std::size_t count) {
                LARGE_INTEGER position{}; position.QuadPart = static_cast<LONGLONG>(offset);
                winrt::check_bool(::SetFilePointerEx(source.get(), position, nullptr, FILE_BEGIN));
                std::vector<unsigned char> data(count);
                DWORD done = 0;
                if (count) winrt::check_bool(::ReadFile(source.get(), data.data(), static_cast<DWORD>(count), &done, nullptr));
                data.resize(done); return data;
            };
            if (!IsExportableLinuxElf(static_cast<std::uint64_t>(standard.EndOfFile.QuadPart),
                                     Plan.Package.Architecture, read))
                return false;
            LARGE_INTEGER zero{};
            winrt::check_bool(::SetFilePointerEx(source.get(), zero, nullptr, FILE_BEGIN));
            // Utilities such as nvidia-smi share the host lxss/lib directory.
            if (role == "LinuxLibrary" && path.filename().wstring().find(L".so") == std::wstring::npos)
            {
                auto name = winrt::to_string(path.filename().wstring());
                if (name != "nvidia-smi" && name != "xpu-smi")
                    return false;
                role = "LinuxTool";
                relative = "linux/bin/" + name;
            }
        }
        if (Plan.Package.Files.size() >= 32768 || !Names.emplace(Fold(relative)).second)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
        auto size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
        if (size > 16ull * 1024 * 1024 * 1024 - Total)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE));
        Parents(relative);
        auto target = Output / Path(winrt::to_hstring(relative).c_str());
        auto attributes = Security.Attributes();
        winrt::handle destination(
            ::CreateFileW(target.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (destination.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        Digest digest;
        std::uint64_t copied = 0;
        for (;;)
        {
            DWORD read = 0;
            winrt::check_bool(
                ::ReadFile(source.get(), Buffer.data(), static_cast<DWORD>(Buffer.size()), &read, nullptr));
            if (!read)
                break;
            if (read > size - copied)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            digest.Add(Buffer.data(), read);
            DWORD offset = 0;
            while (offset < read)
            {
                DWORD written = 0;
                winrt::check_bool(
                    ::WriteFile(destination.get(), Buffer.data() + offset, read - offset, &written, nullptr));
                if (!written)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
                offset += written;
            }
            copied += read;
        }
        FILE_BASIC_INFO after{};
        FILE_STANDARD_INFO remaining{};
        winrt::check_bool(::GetFileInformationByHandleEx(source.get(), FileBasicInfo, &after, sizeof(after)));
        winrt::check_bool(
            ::GetFileInformationByHandleEx(source.get(), FileStandardInfo, &remaining, sizeof(remaining)));
        if (copied != size || remaining.EndOfFile.QuadPart != standard.EndOfFile.QuadPart || !Same(before, after))
            throw winrt::hresult_error(
                HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"An installed driver changed during export; no complete manifest was published.");
        winrt::check_bool(::FlushFileBuffers(destination.get()));
        Plan.Package.Files.push_back({relative, role, digest.Finish(), copied});
        Total += copied;
        return true;
    }

  public:
    // Read-only inventory uses the identical source trust and coherent-runtime
    // selector as copying. These entry points never create output directories.
    static Path TrustedInstalledPath(HANDLE file)
    {
        TrustedSource(file);
        return Path(Final(file));
    }
    static DriverPlan DescribeLinuxRuntimeSources(DriverPlan plan)
    {
        DriverPackageExporter view(std::move(plan), Path{});
        view.SelectLinuxRuntime();
        return std::move(view.Plan);
    }
    DriverPackageExporter(DriverPlan plan, Path output, std::function<void()> beforeManifest = {})
        : Plan(std::move(plan)), Output(std::move(output)), BeforeManifest(std::move(beforeManifest))
    {
    }
    nlohmann::json Export()
    {
        if (!::IsUserAnAdmin())
            throw winrt::hresult_access_denied();
        auto canonical = CheckpointArtifacts::Canonical(winrt::to_string(Output.wstring()));
        Output = Path(canonical);
        auto parents = CheckpointArtifacts::PinAncestors(Output);
        if (::GetFileAttributesW(Output.c_str()) != INVALID_FILE_ATTRIBUTES)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        SelectLinuxRuntime();
        Directory(Output);
        for (auto const &root : Plan.Roots)
        {
            std::error_code error;
            bool directory = std::filesystem::is_directory(root.Path, error);
            if (error || !std::filesystem::exists(root.Path))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND),
                                           L"A selected installed GPU source is unavailable.");
            if (!directory)
            {
                Copy(root.Path, root.Destination, root.Role, root.ElfOnly);
                continue;
            }
            auto pin = CheckpointArtifacts::PinAncestors(root.Path / L"root-pin");
            std::size_t scanned = 0;
            if (root.Recursive)
            {
                for (std::filesystem::recursive_directory_iterator iterator(root.Path), end; iterator != end;
                     ++iterator)
                {
                    if (++scanned > 131072)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
                    auto attributes = ::GetFileAttributesW(iterator->path().c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES)
                        winrt::throw_last_error();
                    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                    {
                        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
                            throw winrt::hresult_access_denied();
                        continue;
                    }
                    auto relative = iterator->path().lexically_relative(root.Path).generic_wstring();
                    Copy(iterator->path(), root.Destination + "/" + winrt::to_string(relative), root.Role,
                         root.ElfOnly);
                }
            }
            else
            {
                for (auto const &item : std::filesystem::directory_iterator(root.Path))
                {
                    if (++scanned > 8192)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
                    if (item.is_directory())
                        continue;
                    if (root.Role == "LinuxLibrary" && BridgeName(item.path()))
                        continue;
                    Copy(item.path(), root.Destination + "/" + winrt::to_string(item.path().filename().wstring()),
                         root.Role, root.ElfOnly);
                }
            }
        }
        if (Plan.Package.Target == "Linux")
        {
            for (auto required : {"linux/lib/libdxcore.so", "linux/lib/libd3d12.so", "linux/lib/libd3d12core.so"})
                if (!Names.count(required))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                                               L"The host has no complete DirectX GPU-PV Linux user-mode library set; "
                                               L"the incomplete export was retained without a manifest.");
        }
        if (BeforeManifest)
            BeforeManifest();
        auto manifest = Manifest::Parse(Plan.Package.Describe());
        if (manifest.Target == "Linux")
            (void)PlanLinuxEnvironment(manifest);
        auto text = manifest.Describe().dump(2) + "\n";
        auto attributes = Security.Attributes();
        winrt::handle file(::CreateFileW((Output / L"gpu-package.json").c_str(), GENERIC_WRITE, 0, &attributes,
                                         CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        DWORD offset = 0;
        while (offset < text.size())
        {
            DWORD written = 0;
            winrt::check_bool(::WriteFile(file.get(), text.data() + offset, static_cast<DWORD>(text.size() - offset),
                                          &written, nullptr));
            if (!written)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
            offset += written;
        }
        winrt::check_bool(::FlushFileBuffers(file.get()));
        return {{"Version", 1},
                {"Success", true},
                {"PackageId", manifest.Id},
                {"TargetOs", manifest.Target},
                {"Architecture", manifest.Architecture},
                {"Directory", winrt::to_string(Output.wstring())},
                {"Files", manifest.Files.size()},
                {"Bytes", Total},
                {"GuestInstallationPerformed", false},
                {"Observations", Plan.Observations}};
    }
};
} // namespace NanaBox::GpuDeployment
