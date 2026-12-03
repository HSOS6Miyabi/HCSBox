// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerBaseOSGuard.h"
#include "HcsLayerOverlayCatalog.h"
#include <memory>
#include <functional>
#include <bcrypt.h>
#include <virtdisk.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "virtdisk.lib")

namespace NanaBox::HcsLayers
{
inline void RequireTrustedOCIExecutable(HANDLE file)
{
    FILE_STANDARD_INFO info{}; FILE_ATTRIBUTE_TAG_INFO tag{};
    winrt::check_bool(::GetFileInformationByHandleEx(file, FileStandardInfo, &info, sizeof(info)));
    winrt::check_bool(::GetFileInformationByHandleEx(file, FileAttributeTagInfo, &tag, sizeof(tag)));
    if (info.Directory || info.DeletePending || (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw winrt::hresult_access_denied();
    PSID owner = nullptr, installer = nullptr; PACL acl = nullptr; PSECURITY_DESCRIPTOR descriptor = nullptr;
    winrt::check_win32(::GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, nullptr, &acl, nullptr, &descriptor));
    struct Free { void* Value; ~Free() { ::LocalFree(Value); } } freeDescriptor{descriptor};
    winrt::check_bool(::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &installer));
    Free freeInstaller{installer};
    auto trusted = [&](PSID sid) { return sid && (::IsWellKnownSid(sid, WinLocalSystemSid) ||
        ::IsWellKnownSid(sid, WinBuiltinAdministratorsSid) || ::EqualSid(sid, installer)); };
    if (!trusted(owner) || !acl || !::IsValidAcl(acl)) throw winrt::hresult_access_denied();
    for (DWORD index = 0; index < acl->AceCount; ++index)
    {
        void* raw = nullptr; winrt::check_bool(::GetAce(acl, index, &raw)); auto header = static_cast<ACE_HEADER*>(raw);
        if ((header->AceFlags & INHERIT_ONLY_ACE) || header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) throw winrt::hresult_access_denied();
        auto allowed = static_cast<ACCESS_ALLOWED_ACE*>(raw); auto mask = allowed->Mask;
        GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS}; ::MapGenericMask(&mask, &mapping);
        if ((mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA | DELETE | WRITE_DAC | WRITE_OWNER)) &&
            !trusted(&allowed->SidStart)) throw winrt::hresult_access_denied();
    }
}
inline std::uint64_t OCIProcessCreation(HANDLE process)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    winrt::check_bool(::GetProcessTimes(process, &created, &exited, &kernel, &user));
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}
inline bool OCIProcessStillRunning(nlohmann::json const& receipt)
{
    auto pid = Unsigned(receipt.at("ProcessId"));
    if (!pid || pid > MAXDWORD) throw winrt::hresult_invalid_argument();
    winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    if (!process)
    {
        auto error = ::GetLastError();
        if (error == ERROR_INVALID_PARAMETER) return false;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    if (OCIProcessCreation(process.get()) != Unsigned(receipt.at("ProcessCreationTime"))) return false;
    auto wait = ::WaitForSingleObject(process.get(), 0);
    if (wait == WAIT_OBJECT_0) return false;
    if (wait == WAIT_TIMEOUT) return true;
    winrt::throw_last_error();
}
// A missing/reused PID cannot prove the exit status of the owned helper.
// Once its kernel process object is gone, Windows cannot recover that status.
inline bool TryOCIProcessExit(nlohmann::json const& journal, DWORD& exitCode)
{
    auto pid = Unsigned(journal.at("ProcessId"));
    auto creation = Unsigned(journal.at("ProcessCreationTime"));
    if (!pid || pid > MAXDWORD || !creation) return false;
    winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
    if (!process)
    {
        auto error = ::GetLastError();
        if (error == ERROR_INVALID_PARAMETER) return false;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    if (OCIProcessCreation(process.get()) != creation) return false;
    auto wait = ::WaitForSingleObject(process.get(), 0);
    if (wait == WAIT_TIMEOUT) return false;
    if (wait != WAIT_OBJECT_0) winrt::throw_last_error();
    winrt::check_bool(::GetExitCodeProcess(process.get(), &exitCode));
    return true;
}
inline nlohmann::json OCIExitProof(nlohmann::json const& journal, DWORD exitCode)
{
    return {{"ProcessId", journal.at("ProcessId")}, {"ProcessCreationTime", journal.at("ProcessCreationTime")},
        {"ExitCode", exitCode}};
}
// Content proof is independent of FileId. Deny concurrent writers/deletion for
// the entire validation; never attach or mount the image.
inline void VerifyOCITemplate(std::filesystem::path const& path, std::string const& identity,
    std::uint64_t expectedSize, std::string const& expectedDigest)
{
    if (expectedSize < 1024 * 1024 || expectedSize > (1ULL << 40) || expectedDigest.size() != 64 ||
        expectedDigest.find_first_not_of("0123456789abcdef") != expectedDigest.npos)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    auto security = RuntimeStorage::RequireProtectedStorage(path);
    winrt::handle file(::CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
    FILE_STANDARD_INFO info{}; FILE_ATTRIBUTE_TAG_INFO tag{};
    winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &info, sizeof(info)));
    winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &tag, sizeof(tag)));
    if (info.Directory || info.DeletePending || info.NumberOfLinks != 1 ||
        (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || info.EndOfFile.QuadPart < 0 ||
        static_cast<std::uint64_t>(info.EndOfFile.QuadPart) != expectedSize ||
        CheckpointArtifacts::Inspect(file.get()).Identity != identity) throw winrt::hresult_access_denied();
    // The VHD parser validates the image format/metadata without granting attach access.
    VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
    OPEN_VIRTUAL_DISK_PARAMETERS parameters{}; parameters.Version = OPEN_VIRTUAL_DISK_VERSION_2;
    parameters.Version2.GetInfoOnly = TRUE; parameters.Version2.ReadOnly = TRUE;
    HANDLE raw = nullptr;
    winrt::check_win32(::OpenVirtualDisk(&type, path.c_str(), VIRTUAL_DISK_ACCESS_GET_INFO,
        OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, &parameters, &raw));
    winrt::handle disk(raw);
    GET_VIRTUAL_DISK_INFO diskInfo{}; diskInfo.Version = GET_VIRTUAL_DISK_INFO_SIZE;
    ULONG bytes = sizeof(diskInfo);
    winrt::check_win32(::GetVirtualDiskInformation(disk.get(), &bytes, &diskInfo, nullptr));
    if (!diskInfo.Size.VirtualSize) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    BCRYPT_HASH_HANDLE hash = nullptr;
    winrt::check_hresult(HRESULT_FROM_NT(::BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0)));
    struct Destroy { BCRYPT_HASH_HANDLE Value; ~Destroy() { ::BCryptDestroyHash(Value); } } cleanup{hash};
    std::vector<BYTE> block(1024 * 1024); std::uint64_t total = 0;
    while (total < expectedSize)
    {
        DWORD count = 0; auto wanted = static_cast<DWORD>((std::min)(expectedSize - total, static_cast<std::uint64_t>(block.size())));
        winrt::check_bool(::ReadFile(file.get(), block.data(), wanted, &count, nullptr));
        if (!count) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));
        total += count;
        winrt::check_hresult(HRESULT_FROM_NT(::BCryptHashData(hash, block.data(), count, 0)));
    }
    BYTE digest[32]{}; winrt::check_hresult(HRESULT_FROM_NT(::BCryptFinishHash(hash, digest, sizeof(digest), 0)));
    constexpr char hex[] = "0123456789abcdef"; std::string actual;
    for (auto value : digest) { actual += hex[value >> 4]; actual += hex[value & 15]; }
    if (actual != expectedDigest) throw winrt::hresult_access_denied();
}
inline nlohmann::json OCIReceipt(Store& store, nlohmann::json const& journal)
{
    auto path = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(journal.at("OperationId").get<std::string>())) + L".receipt.json");
    auto pin = RuntimeStorage::RequireProtectedStorage(path);
    if (CheckpointArtifacts::Inspect(pin.get()).Identity != journal.at("ReceiptIdentity").get<std::string>()) throw winrt::hresult_access_denied();
    auto receipt = nlohmann::json::parse(RuntimeStorage::ReadProtectedText(path, 4096));
    auto version = Unsigned(receipt.at("Version"));
    if (!receipt.is_object() || !((version == 1 && receipt.size() == 16) || (version == 2 && receipt.size() == 18)) || receipt.at("LibraryVersion") != "v0.13.0" ||
        receipt.at("OperationId") != journal.at("OperationId") || receipt.at("LayerId") != journal.at("LayerId") ||
        receipt.at("DirectoryIdentity") != journal.at("DirectoryWitness").at("DirectoryIdentity") ||
        receipt.at("SourceIdentity") != journal.at("SourceIdentity") || receipt.at("SourceDigest") != journal.at("SourceDigest") ||
        !receipt.at("Success").is_boolean() || !receipt.at("EffectsSubmitted").is_boolean() ||
        !receipt.at("UtilityVMRequested").is_boolean() || !receipt.at("UtilityVMProcessed").is_boolean() ||
        Unsigned(receipt.at("HResult")) > UINT32_MAX || Unsigned(receipt.at("ImportedBytes")) > (1ULL << 40) ||
        Unsigned(receipt.at("ProcessCreationTime")) == 0)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    if (Unsigned(journal.at("ProcessId")) != 0 && (receipt.at("ProcessId") != journal.at("ProcessId") ||
        receipt.at("ProcessCreationTime") != journal.at("ProcessCreationTime"))) throw winrt::hresult_access_denied();
    bool success = receipt.at("Success").get<bool>();
    if (success && (!receipt.at("EffectsSubmitted").get<bool>() || Unsigned(receipt.at("HResult")) != 0 ||
        receipt.at("UtilityVMRequested") != receipt.at("UtilityVMProcessed"))) throw winrt::hresult_access_denied();
    if (!success && !(Unsigned(receipt.at("HResult")) & 0x80000000ULL)) throw winrt::hresult_access_denied();
    auto templateIdentity = receipt.at("UtilityVMTemplateIdentity").get<std::string>();
    if (success && receipt.at("UtilityVMRequested").get<bool>())
    {
        // Legacy UVM receipts have no content evidence and cannot authorize Ready.
        if (version != 2) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        LegacyCatalog::Identity(receipt.at("UtilityVMTemplateIdentity"));
        auto utility = store.LayerPath(journal.at("LayerId").get<std::string>()) / L"UtilityVM";
        auto directory = RuntimeStorage::RequireProtectedStorage(utility);
        auto templatePath = utility / L"SystemTemplate.vhdx";
        auto file = RuntimeStorage::RequireProtectedStorage(templatePath);
        if (CheckpointArtifacts::Inspect(file.get()).Identity != templateIdentity) throw winrt::hresult_access_denied();
        CheckpointMaintenance::RequireDiskAllowed(templatePath.wstring());
        VerifyOCITemplate(templatePath, templateIdentity, Unsigned(receipt.at("UtilityVMTemplateSize")),
            receipt.at("UtilityVMTemplateDigest").get<std::string>());
    }
    else if (success && !templateIdentity.empty()) throw winrt::hresult_access_denied();
    if (version == 2 && (!success || !receipt.at("UtilityVMRequested").get<bool>()) &&
        (Unsigned(receipt.at("UtilityVMTemplateSize")) != 0 || receipt.at("UtilityVMTemplateDigest") != ""))
        throw winrt::hresult_access_denied();
    return receipt;
}
inline void FlushOCIReceipt(Store& store, nlohmann::json const& journal)
{
    auto path = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(journal.at("OperationId").get<std::string>())) + L".receipt.json");
    auto trusted = RuntimeStorage::RequireProtectedStorage(path);
    winrt::handle file(::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
    if (CheckpointArtifacts::Inspect(file.get()).Identity != journal.at("ReceiptIdentity").get<std::string>()) throw winrt::hresult_access_denied();
    winrt::check_bool(::FlushFileBuffers(file.get()));
}
// Fixed protected product executable, capability-limited handle inheritance.
// No shell, arbitrary executable, archive extraction script or host volume is
// selected by the request. Timeout never terminates native work or deletes it.
class OCIHelper
{
    std::filesystem::path Executable;
    std::vector<winrt::handle> Ancestors, Inherited;
    winrt::handle ExecutablePin, Source, Root, OpaqueWorkspace;
    std::vector<winrt::handle> ParentPins;
    HANDLE Duplicate(HANDLE original)
    {
        HANDLE raw = nullptr;
        winrt::check_bool(::DuplicateHandle(::GetCurrentProcess(), original, ::GetCurrentProcess(), &raw, 0, TRUE, DUPLICATE_SAME_ACCESS));
        Inherited.emplace_back(raw); return raw;
    }
public:
    OCIHelper(Store& store, std::filesystem::path const& archive)
    {
        std::vector<wchar_t> module(32768);
        auto count = ::GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (!count || count >= module.size()) winrt::throw_last_error();
        Executable = std::filesystem::path(std::wstring(module.data(), count)).parent_path() / L"NanaBox.OciLayerImport.exe";
        Ancestors = CheckpointArtifacts::PinAncestors(Executable);
        ExecutablePin.attach(::CreateFileW(Executable.c_str(), GENERIC_READ | READ_CONTROL | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (ExecutablePin.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        RequireTrustedOCIExecutable(ExecutablePin.get());
        auto sourceAncestors = CheckpointArtifacts::PinAncestors(archive);
        for (auto& pin : sourceAncestors) Ancestors.push_back(std::move(pin));
        auto sourceTrust = RuntimeStorage::RequireProtectedStorage(archive);
        Source.attach(::CreateFileW(archive.c_str(), GENERIC_READ | READ_CONTROL | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (Source.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        if (CheckpointArtifacts::Inspect(Source.get()).Identity != CheckpointArtifacts::Inspect(sourceTrust.get()).Identity)
            throw winrt::hresult_access_denied();
        auto finalName = [](HANDLE handle)
        {
            std::vector<wchar_t> name(32768);
            auto length = ::GetFinalPathNameByHandleW(handle, name.data(), static_cast<DWORD>(name.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
            if (!length) winrt::throw_last_error();
            if (length >= name.size()) throw winrt::hresult_invalid_argument();
            return std::wstring(name.data(), length);
        };
        auto rootPin = RuntimeStorage::RequireProtectedStorage(store.RootPath());
        auto rootName = finalName(rootPin.get()), sourceName = finalName(Source.get());
        while (!rootName.empty() && rootName.back() == L'\\') rootName.pop_back();
        if (sourceName.size() >= rootName.size() &&
            ::CompareStringOrdinal(rootName.c_str(), static_cast<int>(rootName.size()), sourceName.c_str(), static_cast<int>(rootName.size()), TRUE) == CSTR_EQUAL &&
            (sourceName.size() == rootName.size() || sourceName[rootName.size()] == L'\\' || sourceName[rootName.size()] == L':'))
            throw winrt::hresult_invalid_argument(L"The OCI archive cannot come from the managed layer store, including path aliases.");
        FILE_STANDARD_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(Source.get(), FileStandardInfo, &info, sizeof(info)));
        if (info.Directory || info.EndOfFile.QuadPart <= 0 || static_cast<ULONGLONG>(info.EndOfFile.QuadPart) > (1ULL << 40))
            throw winrt::hresult_invalid_argument();
    }
    std::string SourceIdentity() const { return CheckpointArtifacts::Inspect(Source.get()).Identity; }
    HRESULT Run(Store& store, nlohmann::json& journal, std::function<void(char const*)> const& publish, nlohmann::json& proof)
    {
        using Json = nlohmann::json;
        Root = store.PinOwnedDirectory(journal.at("DirectoryWitness"));
        auto cap = [&](Json const& witness, HANDLE handle)
        {
            return Json{{"Path", winrt::to_string(store.LayerPath(witness.at("LayerId").get<std::string>()).wstring())},
                {"Identity", witness.at("DirectoryIdentity")}, {"Handle", reinterpret_cast<std::uintptr_t>(Duplicate(handle))}};
        };
        Json request{{"Version", 1}, {"OperationId", journal.at("OperationId")}, {"LayerId", journal.at("LayerId")},
            {"SourceHandle", reinterpret_cast<std::uintptr_t>(Duplicate(Source.get()))}, {"SourceIdentity", SourceIdentity()},
            {"SourceDigest", journal.at("SourceDigest")}, {"Root", cap(journal.at("DirectoryWitness"), Root.get())},
            {"Parents", Json::array()}};
        for (auto const& witness : journal.at("ParentWitnesses"))
        {
            ParentPins.push_back(store.PinOwnedDirectory(witness));
            request["Parents"].push_back(cap(witness, ParentPins.back().get()));
        }
        CheckpointArtifacts::CreationSecurity security;
        if (journal.contains("OpaqueLease"))
        {
            auto workspacePath = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(journal.at("OperationId").get<std::string>())) + L".work");
            // CREATE_NEW semantics: an existing directory is never enrolled or
            // repaired. Leave every failed/uncertain workspace for recovery.
            winrt::check_bool(::CreateDirectoryW(workspacePath.c_str(), &security.Attributes));
            OpaqueWorkspace = RuntimeStorage::RequireProtectedStorage(workspacePath);
            FILE_ID_INFO info{};
            winrt::check_bool(::GetFileInformationByHandleEx(OpaqueWorkspace.get(), FileIdInfo, &info, sizeof(info)));
            constexpr char hex[] = "0123456789abcdef";
            auto identity = std::to_string(info.VolumeSerialNumber) + ":";
            for (auto byte : info.FileId.Identifier) { identity += hex[byte >> 4]; identity += hex[byte & 15]; }
            auto lockIdentity = CheckpointArtifacts::Inspect(store.OCILeaseLock()).Identity;
            journal["OpaqueLease"]["Workspace"] = {{"Path", winrt::to_string(workspacePath.wstring())}, {"Identity", identity}};
            journal["OpaqueLease"]["LockIdentity"] = lockIdentity;
            request["OpaqueWorkspace"] = {{"Path", winrt::to_string(workspacePath.wstring())}, {"Identity", identity},
                {"Handle", reinterpret_cast<std::uintptr_t>(Duplicate(OpaqueWorkspace.get()))}};
            request["OpaqueLeaseHandle"] = reinterpret_cast<std::uintptr_t>(Duplicate(store.OCILeaseLock()));
            request["OpaqueLeaseIdentity"] = lockIdentity;
        }
        auto receiptPath = store.RootPath() / (L"oci-" + std::wstring(winrt::to_hstring(journal.at("OperationId").get<std::string>())) + L".receipt.json");
        winrt::handle receipt(::CreateFileW(receiptPath.c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL,
            FILE_SHARE_READ, &security.Attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (receipt.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        journal["ReceiptIdentity"] = CheckpointArtifacts::Inspect(receipt.get()).Identity;
        request["ReceiptIdentity"] = journal.at("ReceiptIdentity");
        request["ReceiptHandle"] = reinterpret_cast<std::uintptr_t>(Duplicate(receipt.get()));
        HANDLE readRaw = nullptr, writeRaw = nullptr;
        winrt::check_bool(::CreatePipe(&readRaw, &writeRaw, nullptr, 65536));
        winrt::handle read(readRaw), write(writeRaw);
        auto childRead = Duplicate(read.get());
        SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
        winrt::handle null(::CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &inheritable, OPEN_EXISTING, 0, nullptr));
        if (null.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        std::vector<HANDLE> handles;
        for (auto const& handle : Inherited) handles.push_back(handle.get()); handles.push_back(null.get());
        SIZE_T size = 0; ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) winrt::throw_last_error();
        std::vector<std::uint8_t> buffer(size);
        auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        winrt::check_bool(::InitializeProcThreadAttributeList(attributes, 1, 0, &size));
        struct Destroy { LPPROC_THREAD_ATTRIBUTE_LIST Value; ~Destroy() { ::DeleteProcThreadAttributeList(Value); } } destroy{attributes};
        winrt::check_bool(::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles.data(), handles.size() * sizeof(HANDLE), nullptr, nullptr));
        STARTUPINFOEXW startup{}; startup.StartupInfo.cb = sizeof(startup); startup.lpAttributeList = attributes;
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = null.get(); startup.StartupInfo.hStdOutput = null.get(); startup.StartupInfo.hStdError = null.get();
        auto command = L"\"" + Executable.wstring() + L"\" --inherited-request " + std::to_wstring(reinterpret_cast<std::uintptr_t>(childRead));
        std::vector<wchar_t> mutableCommand(command.begin(), command.end()); mutableCommand.push_back(L'\0');
        auto text = request.dump(); if (text.size() > 65536) throw winrt::hresult_invalid_argument();
        publish("ImportIntent"); // Receipt identity and every capability are durable first.
        PROCESS_INFORMATION process{};
        winrt::check_bool(::CreateProcessW(Executable.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, Executable.parent_path().c_str(), &startup.StartupInfo, &process));
        winrt::handle child(process.hProcess), thread(process.hThread);
        // The child now retains its own exact source/root/parent/receipt pins.
        Inherited.clear(); receipt.close(); read.close();
        journal["ProcessId"] = process.dwProcessId; journal["ProcessCreationTime"] = OCIProcessCreation(child.get());
        publish("HelperStarted");
        DWORD offset = 0;
        while (offset < text.size())
        {
            DWORD written = 0;
            winrt::check_bool(::WriteFile(write.get(), text.data() + offset, static_cast<DWORD>(text.size() - offset), &written, nullptr));
            if (!written) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT)); offset += written;
        }
        write.close();
        auto wait = ::WaitForSingleObject(child.get(), 30 * 60 * 1000);
        if (wait == WAIT_TIMEOUT) return E_PENDING;
        if (wait != WAIT_OBJECT_0) winrt::throw_last_error();
        DWORD exit = 0; winrt::check_bool(::GetExitCodeProcess(child.get(), &exit));
        journal["HelperExit"] = OCIExitProof(journal, exit);
        publish("HelperExited");
        proof = OCIReceipt(store, journal);
        if (exit != 0 || !proof.at("Success").get<bool>())
        {
            auto code = static_cast<std::uint32_t>(Unsigned(proof.at("HResult")));
            return static_cast<HRESULT>(code ? code : static_cast<std::uint32_t>(E_FAIL));
        }
        FlushOCIReceipt(store, journal);
        return S_OK;
    }
};
} // namespace NanaBox::HcsLayers
