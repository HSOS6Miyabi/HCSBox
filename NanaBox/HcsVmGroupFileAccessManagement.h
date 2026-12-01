// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsVmGroupFileAccessRequest.h"
#include "CheckpointArtifactFile.h"
#include "HostComputeCpuGroups.h"
#include "HcsNamespaceIdentity.h"
#include <ShlObj.h>

namespace NanaBox::HcsVmGroupFiles
{
inline std::string Sid(PSID value)
{
    PWSTR text = nullptr;
    winrt::check_bool(::ConvertSidToStringSidW(value, &text));
    struct Free { PWSTR Value; ~Free() { ::LocalFree(Value); } } free{text};
    return winrt::to_string(text);
}
inline std::string CallerSid()
{
    winrt::handle token;
    if (!::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, token.put()))
    {
        if (::GetLastError() != ERROR_NO_TOKEN || !::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put()))
            winrt::throw_last_error();
    }
    DWORD size = 0;
    if (::GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size) || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || size > 65536)
        throw winrt::hresult_error(E_UNEXPECTED);
    std::vector<unsigned char> buffer(size);
    winrt::check_bool(::GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size));
    return Sid(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid);
}
inline Json Stamp(HANDLE file)
{
    auto value = CheckpointArtifacts::Inspect(file);
    return {{"Identity", value.Identity}, {"Creation", value.Creation}, {"Write", value.Write}, {"Change", value.Change},
        {"Length", value.Length}, {"Allocated", value.Allocated}};
}
inline bool SameContent(Json before, Json after)
{
    // A successful ACL change can update change time. Retain it as the next
    // operation's exact witness, while verifying all content fields here.
    before.erase("Change"); after.erase("Change"); return before == after;
}
inline std::string Hex(void const* raw, size_t length)
{
    auto data = static_cast<unsigned char const*>(raw); std::string result;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) { result += hex[data[i] >> 4]; result += hex[data[i] & 15]; }
    return result;
}
inline Json Acl(HANDLE file)
{
    PSID owner = nullptr, group = nullptr; PACL acl = nullptr; PSECURITY_DESCRIPTOR descriptor = nullptr;
    winrt::check_win32(::GetSecurityInfo(file, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, &group, &acl, nullptr, &descriptor));
    struct Free { PSECURITY_DESCRIPTOR Value; ~Free() { ::LocalFree(Value); } } free{descriptor};
    SECURITY_DESCRIPTOR_CONTROL control{}; DWORD revision = 0;
    winrt::check_bool(::GetSecurityDescriptorControl(descriptor, &control, &revision));
    if (!CheckpointArtifacts::Trusted(owner) || !acl || !::IsValidAcl(acl) ||
        !(control & SE_DACL_PROTECTED) || acl->AclSize > 8192 || acl->AceCount > 64)
        throw winrt::hresult_access_denied(L"The file must retain bounded protected administrative ownership.");
    Json aces = Json::array();
    for (DWORD i = 0; i < acl->AceCount; ++i)
    {
        void* raw = nullptr; winrt::check_bool(::GetAce(acl, i, &raw));
        auto header = static_cast<ACE_HEADER*>(raw);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE && header->AceType != ACCESS_DENIED_ACE_TYPE)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"Unsupported ACE layout; no permission changes are permitted.");
        auto ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if (header->AceSize < offsetof(ACCESS_ALLOWED_ACE, SidStart) + 8 ||
            ::GetLengthSid(&ace->SidStart) + offsetof(ACCESS_ALLOWED_ACE, SidStart) > header->AceSize ||
            !::IsValidSid(&ace->SidStart))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_ACL));
        aces.push_back({{"Type", header->AceType}, {"Flags", header->AceFlags}, {"Mask", ace->Mask},
            {"Sid", Sid(&ace->SidStart)}, {"Bytes", Hex(raw, header->AceSize)}});
    }
    // A lossless fingerprint, not a lossy hash: owner/group/control, ACL
    // revision, and every ordered ACE byte. Padding beyond ACEs is immaterial.
    return {{"Owner", Sid(owner)}, {"Group", group ? Sid(group) : ""},
        {"Control", static_cast<unsigned>(control)}, {"AclRevision", acl->AclRevision}, {"Aces", aces}};
}
inline Json StripGroup(Json acl, bool requireReadOnly)
{
    Json aces = Json::array(); unsigned removed = 0;
    for (auto const& ace : acl.at("Aces"))
    {
        if (ace.at("Sid") != GroupSid) { aces.push_back(ace); continue; }
        ++removed;
        DWORD mask = ace.at("Mask").get<DWORD>();
        GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        ::MapGenericMask(&mask, &mapping);
        if (requireReadOnly && (ace.at("Type") != ACCESS_ALLOWED_ACE_TYPE || ace.at("Flags") != 0 ||
            !mask || (mask & ~static_cast<DWORD>(FILE_GENERIC_READ))))
            throw winrt::hresult_access_denied(L"The observed group grant is not an explicit read-only owned delta.");
    }
    if (requireReadOnly && (!removed || removed > 4)) throw winrt::hresult_access_denied(L"A bounded group grant was not observed.");
    acl["Aces"] = aces; return acl;
}
class Api
{
    using Function = HRESULT(WINAPI*)(PCWSTR);
    HMODULE Module = nullptr; Function Grant = nullptr, Revoke = nullptr;
public:
    Api()
    {
        Module = ::LoadLibraryExW(L"computecore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (Module)
        {
            Grant = reinterpret_cast<Function>(::GetProcAddress(Module, "HcsGrantVmGroupAccess"));
            Revoke = reinterpret_cast<Function>(::GetProcAddress(Module, "HcsRevokeVmGroupAccess"));
        }
    }
    ~Api() { if (Module) ::FreeLibrary(Module); }
    Api(Api const&) = delete; Api& operator=(Api const&) = delete;
    bool Available() const { return Grant && Revoke; }
    HRESULT Change(std::wstring const& path, bool grant) const
    {
        if (!Available()) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        return (grant ? Grant : Revoke)(path.c_str());
    }
};
inline Json Capabilities()
{
    Api api;
    return {{"Version", 1}, {"Success", true}, {"Scope", Scope}, {"GroupSid", GroupSid},
        {"NativeApisAvailable", api.Available()}, {"GrantSupported", api.Available()}, {"RevokeSupported", api.Available()},
        {"CatalogOwnedFilesOnly", true}, {"ReadOnlyGrant", true}, {"UncertainRecoverySupported", false},
        {"ArbitraryExistingFileEnrollment", false}, {"SelectedGroupSupported", false}};
}
class Store
{
    std::filesystem::path Root;
    std::vector<winrt::handle> Ancestors;
    winrt::handle RootPin, Lock;
public:
    Store()
    {
        PWSTR raw = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &raw));
        struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{raw};
        Root = std::filesystem::path(raw) / L"NanaBox.HcsVmGroupAccess";
        (void)CheckpointArtifacts::Canonical(winrt::to_string(Root.wstring()));
        Ancestors = CheckpointArtifacts::PinAncestors(Root);
        CheckpointArtifacts::CreationSecurity security;
        if (!::CreateDirectoryW(Root.c_str(), &security.Attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
            winrt::throw_last_error();
        RootPin = RuntimeStorage::RequireProtectedStorage(Root);
        FILE_STANDARD_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(RootPin.get(), FileStandardInfo, &info, sizeof(info)));
        if (!info.Directory) throw winrt::hresult_access_denied();
        Lock.attach(::CreateFileW((Root / L"ledger.lock").c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL,
            0, &security.Attributes, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (Lock.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(Lock.get()); (void)CheckpointArtifacts::Inspect(Lock.get());
    }
    std::filesystem::path Path(std::string const& id) const
    { return Root / (std::wstring(winrt::to_hstring(CanonicalNativeCheckpointId(id))) + L".data"); }
    Json Read() const
    {
        auto path = Root / L"ledger.json";
        if (::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            auto error = ::GetLastError();
            if (error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            return {{"Version", 2}, {"Revision", 0}, {"Files", Json::array()}, {"Entries", Json::array()}};
        }
        auto value = Json::parse(RuntimeStorage::ReadProtectedText(path, 8 * 1024 * 1024));
        if (!value.is_object() || value.size() != 4 || value.at("Version") != 2 ||
            !value.at("Entries").is_array() || value.at("Entries").size() > 256 ||
            !value.at("Files").is_array() || value.at("Files").size() > 32)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        (void)Number(value.at("Revision")); std::set<std::string> ids;
        for (auto const& file : value.at("Files"))
        {
            auto id = CanonicalNativeCheckpointId(file.at("Id").get<std::string>());
            if (!ids.emplace(id).second || !file.at("OwnerSid").is_string() ||
                (file.at("Phase") != "Creating" && file.at("Phase") != "Private" && file.at("Phase") != "Granted" &&
                 file.at("Phase") != "Pending" && file.at("Phase") != "Uncertain"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        }
        ids.clear();
        for (auto const& entry : value.at("Entries"))
            if (!ids.emplace(CanonicalNativeCheckpointId(entry.at("RequestId").get<std::string>())).second ||
                !entry.at("OwnerSid").is_string() || entry.at("Scope") != Scope)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        return value;
    }
    void Write(Json const& ledger) const
    {
        auto text = ledger.dump(2) + "\n";
        if (text.size() > 8 * 1024 * 1024) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
        auto temporary = Root / L"ledger.pending";
        CheckpointArtifacts::CreationSecurity security;
        {
            winrt::handle file(::CreateFileW(temporary.c_str(), GENERIC_WRITE | READ_CONTROL, 0,
                &security.Attributes, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            CheckpointArtifacts::PrivateAcl(file.get()); DWORD offset = 0;
            while (offset < text.size())
            {
                DWORD written = 0;
                winrt::check_bool(::WriteFile(file.get(), text.data() + offset,
                    static_cast<DWORD>(text.size() - offset), &written, nullptr));
                if (!written) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
                offset += written;
            }
            winrt::check_bool(::FlushFileBuffers(file.get()));
        }
        winrt::check_bool(::MoveFileExW(temporary.c_str(), (Root / L"ledger.json").c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        if (Read() != ledger) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
};
inline winrt::handle Pin(std::filesystem::path const& path)
{
    winrt::handle file(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
    wchar_t final[32768]{};
    auto size = ::GetFinalPathNameByHandleW(file.get(), final, ARRAYSIZE(final), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!size || size >= ARRAYSIZE(final)) winrt::throw_last_error();
    std::wstring actual(final, size); if (actual.rfind(L"\\\\?\\", 0) == 0) actual.erase(0, 4);
    if (::_wcsicmp(actual.c_str(), path.c_str())) throw winrt::hresult_access_denied();
    (void)Stamp(file.get()); return file;
}
}

namespace NanaBox
{
inline nlohmann::json ExecuteHcsVmGroupFileAccessManagement(nlohmann::json const& input)
{
    using namespace HcsVmGroupFiles;
    // Every request field is validated by the genuinely pure production parser
    // before even administrator/token checks, directory creation or ACL reads.
    auto request = Parse(input);
    auto const& action = request.ActionName;
    bool capabilities = request.Operation == Action::Capabilities, list = request.Operation == Action::Journal,
        inspect = request.Operation == Action::Inspect, create = request.Operation == Action::CreateFile,
        grant = request.Operation == Action::Grant, revoke = request.Operation == Action::Revoke;
    HostCpuGroups::RequireAdministrator();
    if (capabilities) return Capabilities();
    auto owner = CallerSid();
    if (request.OwnerSid != owner) throw winrt::hresult_access_denied();
    Store store; auto ledger = store.Read();
    if (list)
    {
        Json entries = Json::array(), files = Json::array();
        for (auto const& entry : ledger.at("Entries")) if (entry.at("OwnerSid") == owner) entries.push_back(entry);
        for (auto const& file : ledger.at("Files")) if (file.at("OwnerSid") == owner) files.push_back(file);
        return {{"Version", 1}, {"Success", true}, {"Scope", Scope}, {"Revision", ledger.at("Revision")}, {"Entries", entries}, {"Files", files}};
    }
    Json* selected = nullptr;
    if (!create)
    {
        auto const& id = request.Id;
        for (auto& item : ledger.at("Files")) if (item.at("Id") == id && item.at("OwnerSid") == owner) selected = &item;
        if (!selected) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    if (inspect)
    {
        auto file = Pin(store.Path(selected->at("Id").get<std::string>()));
        auto stamp = Stamp(file.get()), acl = Acl(file.get());
        return {{"Version", 1}, {"Success", true}, {"Scope", Scope}, {"Revision", ledger.at("Revision")},
            {"File", *selected}, {"ObservedIdentity", stamp}, {"ObservedAclFingerprint", acl},
            {"MatchesRecorded", selected->contains("Identity") && selected->at("Identity") == stamp &&
                selected->contains("CurrentAcl") && selected->at("CurrentAcl") == acl}};
    }
    auto revision = request.ExpectedRevision;
    if (revision != Number(ledger.at("Revision"))) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if (ledger.at("Entries").size() >= 256 || revision > UINT64_MAX - 2)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
    auto const& requestId = request.RequestId;
    for (auto const& entry : ledger.at("Entries")) if (entry.at("RequestId") == requestId)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    Json journal{{"RequestId", requestId}, {"Action", action}, {"OwnerSid", owner}, {"Scope", Scope},
        {"Status", "Pending"}, {"NativeCalled", false}, {"NativeCallMayHaveRun", false}, {"HResult", 0}};
    if (create)
    {
        if (ledger.at("Files").size() >= 32) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
        auto const& sourceText = request.SourceFilePath;
        auto sourcePath = CheckpointArtifacts::Canonical(sourceText);
        if (::_wcsicmp(sourcePath.c_str(), winrt::to_hstring(sourceText).c_str()))
            throw winrt::hresult_invalid_argument(L"Use a canonical local absolute source path.");
        auto sourceAncestors = CheckpointArtifacts::PinAncestors(sourcePath);
        winrt::handle source(::CreateFileW(sourcePath.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (source.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(source.get()); auto sourceStamp = Stamp(source.get());
        if (Number(sourceStamp.at("Length")) > 1024ull * 1024 * 1024) throw winrt::hresult_invalid_argument(L"Owned source files are bounded to one GiB.");
        auto id = HcsNamespaceIdentity::NewKernelId();
        Json item{{"Id", id}, {"FilePath", winrt::to_string(store.Path(id).wstring())},
            {"OwnerSid", owner}, {"Phase", "Creating"}, {"OperationId", requestId}};
        journal["Id"] = id; journal["SourceIdentity"] = sourceStamp;
        ledger["Files"].push_back(item); ledger["Entries"].push_back(journal); ledger["Revision"] = revision + 1; store.Write(ledger);
        try
        {
            CheckpointArtifacts::CreationSecurity security;
            winrt::handle target(::CreateFileW(store.Path(id).c_str(), GENERIC_WRITE | READ_CONTROL | FILE_READ_ATTRIBUTES,
                0, &security.Attributes, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (target.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            std::vector<char> buffer(1024 * 1024); std::uint64_t total = 0;
            for (;;)
            {
                DWORD read = 0; winrt::check_bool(::ReadFile(source.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr));
                if (!read) break;
                total += read; if (total > Number(sourceStamp.at("Length"))) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                DWORD offset = 0;
                while (offset < read)
                {
                    DWORD written = 0; winrt::check_bool(::WriteFile(target.get(), buffer.data() + offset, read - offset, &written, nullptr));
                    if (!written) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT)); offset += written;
                }
            }
            winrt::check_bool(::FlushFileBuffers(target.get()));
            if (total != Number(sourceStamp.at("Length")) || Stamp(source.get()) != sourceStamp)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            // Last-write timestamps are finalized when the writer closes.
            // Reopen under the still-pinned protected store before enrollment.
            target.close(); auto targetPin = Pin(store.Path(id));
            CheckpointArtifacts::PrivateAcl(targetPin.get()); auto acl = Acl(targetPin.get());
            if (StripGroup(acl, false) != acl) throw winrt::hresult_access_denied(L"A new private file cannot contain pre-existing VM group access.");
            item["Identity"] = Stamp(targetPin.get()); item["BaselineAcl"] = acl; item["CurrentAcl"] = acl; item["Phase"] = "Private";
            journal["After"] = item; journal["Status"] = "Completed";
        }
        catch (...) { item["Phase"] = "Uncertain"; journal["Status"] = "Uncertain"; journal["HResult"] = static_cast<std::uint32_t>(Mile::WinRT::ToHResultError().code()); }
        ledger["Files"].back() = item; ledger["Entries"].back() = journal; ledger["Revision"] = revision + 2; store.Write(ledger);
        return {{"Version", 1}, {"Success", journal.at("Status") == "Completed"}, {"Scope", Scope},
            {"Revision", ledger.at("Revision")}, {"File", item}, {"Journal", journal}};
    }
    Api api;
    if ((grant && selected->at("Phase") != "Private") || (revoke && selected->at("Phase") != "Granted"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Only a proven private file or proven owned grant can transition; uncertain operations cannot be retried.");
    auto path = store.Path(selected->at("Id").get<std::string>()); auto file = Pin(path);
    auto beforeStamp = Stamp(file.get()), beforeAcl = Acl(file.get());
    if (beforeStamp != selected->at("Identity") || beforeAcl != selected->at("CurrentAcl") ||
        request.ExpectedFileIdentity != beforeStamp.at("Identity").get<std::string>() || request.ExpectedAclFingerprint != beforeAcl)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto baseline = selected->at("BaselineAcl");
    if ((grant && beforeAcl != baseline) || (revoke && StripGroup(beforeAcl, true) != baseline) || StripGroup(baseline, false) != baseline)
        throw winrt::hresult_access_denied(L"Only the exact owned group grant may be revoked.");
    journal["Id"] = selected->at("Id"); journal["BeforeIdentity"] = beforeStamp; journal["BeforeAcl"] = beforeAcl;
    if (!api.Available())
    {
        journal["Status"] = "Unsupported"; journal["Reason"] = "VmGroupAccessExportsUnavailable";
        journal["HResult"] = static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        ledger["Entries"].push_back(journal); ledger["Revision"] = revision + 1; store.Write(ledger);
        return {{"Version", 1}, {"Success", false}, {"Scope", Scope}, {"Revision", ledger.at("Revision")}, {"Journal", journal}};
    }
    journal["NativeCallMayHaveRun"] = true;
    selected->at("Phase") = "Pending"; (*selected)["OperationId"] = requestId;
    ledger["Entries"].push_back(journal); ledger["Revision"] = revision + 1; store.Write(ledger);
    // Recheck immediately after flushing intent. No rollback or automatic retry
    // is safe once the path-only native ACL mutation may have run.
    try
    {
        if (Stamp(file.get()) != beforeStamp || Acl(file.get()) != beforeAcl)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        journal["NativeCalled"] = true;
        auto status = api.Change(path.wstring(), grant); journal["HResult"] = static_cast<std::uint32_t>(status);
        auto afterStamp = Stamp(file.get()), afterAcl = Acl(file.get());
        journal["AfterIdentity"] = afterStamp; journal["AfterAcl"] = afterAcl;
        if (FAILED(status)) winrt::throw_hresult(status);
        if (!SameContent(beforeStamp, afterStamp) || (grant ? StripGroup(afterAcl, true) != baseline : afterAcl != baseline))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The observed ACL is not the exact expected owned transition.");
        (*selected)["Identity"] = afterStamp; (*selected)["CurrentAcl"] = afterAcl;
        (*selected)["Phase"] = grant ? "Granted" : "Private";
        journal["Status"] = "Completed";
    }
    catch (...)
    {
        (*selected)["Phase"] = "Uncertain"; journal["Status"] = "Uncertain";
        journal["ValidationHResult"] = static_cast<std::uint32_t>(Mile::WinRT::ToHResultError().code());
    }
    ledger["Entries"].back() = journal; ledger["Revision"] = revision + 2; store.Write(ledger);
    return {{"Version", 1}, {"Success", journal.at("Status") == "Completed"}, {"Scope", Scope},
        {"Revision", ledger.at("Revision")}, {"File", *selected}, {"Journal", journal}};
}
}
