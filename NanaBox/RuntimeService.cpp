#include "pch.h"
#include "RuntimeBuildIdentity.h"
#include "WorkspaceRefreshPolicy.h"
#include "RuntimeService.h"
#include "ManagedPowerDelegation.h"
#include "ManagedColdStartReservation.h"
#include "ManagedColdStartRecovery.h"
#include "DelegatedColdStartStorage.h"
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include "RuntimeErrorDetail.h"
#include "HcsHostedSystemDependencies.h"
#include "HcsHostedSystemMutationGate.h"
#include "HcsNamespaceConfiguration.h"
#include "HcsStoppedOwnership.h"
#include "HcsMigrationOfflineSource.h"
#include "HcsMigrationPeerEnrollment.h"
#include "HcsMigrationStorageProbe.h"
#include "HcsMigrationStartAdmission.h"
#include "NativeCheckpointCoordinator.h"
#include "HcsCloneStorage.h"
#include "NativeCheckpointRequest.h"
#include "CheckpointArtifactNative.h"
#include "VirtualMachineRuntime.h"
#include "RuntimeControl.h"
#include "RuntimeControlProtocol.h"
#include "RuntimeStorageTrust.h"
#include "ConfigurationManager.h"
#include "Utils.h"
#include "GuestFilesystemApproval.h"
#include "ScopedGuestFilesystemShareStage.h"
#include "HostDhcpLifecycle.h"
#include "HcsContainerManagement.h"
#include "WcowUtilityVmConfiguration.h"
#include "GuestFilesystemRuntimeBinding.h"
#include "GuestFilesystemInventoryModel.h"
#include "GuestFilesystemInventoryRpc.h"
#include "GuestFilesystemMaintenanceRpc.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemUsers.h"
#include <Mile.Helpers.h>
#include <ShlObj.h>
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <atomic>
#include <filesystem>
#include <future>
#include <map>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <vector>
#include <string_view>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
    using Json = nlohmann::json;
    namespace Fs = std::filesystem;
    using NanaBox::RuntimeStorage::CheckNoReparse;
    using NanaBox::RuntimeStorage::RequireProtectedStorage;
    struct ServiceHandleTraits
    {
        using type = SC_HANDLE;
        static void close(type Value) noexcept { ::CloseServiceHandle(Value); }
        static constexpr type invalid() noexcept { return nullptr; }
    };
    using ServiceHandle = winrt::handle_type<ServiceHandleTraits>;
    constexpr wchar_t ServiceSecurity[] = L"O:BAG:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)";
    constexpr DWORD WakeControl = 128;

    struct Descriptor
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        Descriptor() { winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(ServiceSecurity, SDDL_REVISION_1, &Value, nullptr)); }
        ~Descriptor() { ::LocalFree(Value); }
        SECURITY_ATTRIBUTES Attributes() const { return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE}; }
    };
    void Protect(Fs::path const& Path)
    {
        Descriptor Security;
        PSID Owner = nullptr; PACL Acl = nullptr; BOOL Present = FALSE, Defaulted = FALSE;
        winrt::check_bool(::GetSecurityDescriptorOwner(Security.Value, &Owner, &Defaulted));
        winrt::check_bool(::GetSecurityDescriptorDacl(Security.Value, &Present, &Acl, &Defaulted));
        winrt::check_hresult(HRESULT_FROM_WIN32(::SetNamedSecurityInfoW(const_cast<LPWSTR>(Path.c_str()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            Owner, nullptr, Acl, nullptr)));
    }
    void CreateProtectedDirectory(Fs::path const& Path)
    {
        CheckNoReparse(Path);
        Descriptor Security;
        auto Attributes = Security.Attributes();
        if (!::CreateDirectoryW(Path.c_str(), &Attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS) winrt::throw_last_error();
        auto Guard = RequireProtectedStorage(Path);
        FILE_ATTRIBUTE_TAG_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(), FileAttributeTagInfo, &Information, sizeof(Information)));
        if (!(Information.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            throw winrt::hresult_access_denied(L"A runtime service directory is required.");
    }
    std::wstring DefaultRoot()
    {
        PWSTR Data = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &Data));
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Data); });
        return (Fs::path(Data) / L"NanaBox" / L"Runtime").wstring();
    }
    void ValidateName(std::wstring const& Name)
    {
        if (Name != L"NanaBox.Runtime" && Name.rfind(L"NanaBox.Runtime.Test-", 0) != 0)
            throw winrt::hresult_invalid_argument(L"Invalid runtime service name.");
        if (Name.size() > 128 || std::any_of(Name.begin(), Name.end(), [](wchar_t C)
            { return !((C >= L'a' && C <= L'z') || (C >= L'A' && C <= L'Z') || (C >= L'0' && C <= L'9') || C == L'.' || C == L'-'); }))
            throw winrt::hresult_invalid_argument(L"Invalid runtime service name.");
    }
    void ValidatePolicy(Json const& Policy)
    {
        auto Start = Policy.value("StartAction", std::string("Nothing"));
        auto Stop = Policy.value("StopAction", std::string("Shutdown"));
        if ((Start != "Nothing" && Start != "Start" && Start != "StartIfRunning") ||
            (Stop != "Shutdown" && Stop != "Save" && Stop != "TurnOff"))
            throw winrt::hresult_invalid_argument(L"Invalid virtual machine lifecycle action.");
        for (auto [Key, Maximum] : {std::pair{"StartDelaySeconds", 86400ULL}, {"StopTimeoutSeconds", 600ULL}})
            if (Policy.contains(Key) && (!Policy.at(Key).is_number_integer() ||
                Policy.at(Key).get<std::int64_t>() < 0 || Policy.at(Key).get<std::uint64_t>() > Maximum ||
                (std::string_view(Key) == "StopTimeoutSeconds" && Policy.at(Key).get<std::uint64_t>() < 1)))
                throw winrt::hresult_invalid_argument(L"Invalid lifecycle timeout or delay.");
        if (Policy.contains("ForceOnTimeout") && !Policy.at("ForceOnTimeout").is_boolean())
            throw winrt::hresult_invalid_argument(L"ForceOnTimeout must be Boolean.");
    }
    Json NormalizePolicy(Json const& Policy)
    {
        ValidatePolicy(Policy);
        return {{"StartAction", Policy.value("StartAction", "Nothing")}, {"StopAction", Policy.value("StopAction", "Shutdown")},
            {"StartDelaySeconds", Policy.value("StartDelaySeconds", 0u)}, {"StopTimeoutSeconds", Policy.value("StopTimeoutSeconds", 120u)},
            {"ForceOnTimeout", Policy.value("ForceOnTimeout", false)}};
    }
    void RequireNoPersistedDelegatedColdStart(Json const& row);

    struct Catalog
    {
        Fs::path Root;
        std::wstring Name;
        Catalog(std::wstring const& Directory, std::wstring const& ServiceName) : Root(::GetAbsolutePath(Directory)), Name(ServiceName)
        {
            ValidateName(Name);
            if (Root == Root.root_path()) throw winrt::hresult_invalid_argument(L"A service data directory is required.");
            if (Name == L"NanaBox.Runtime" && ::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) != 0)
                throw winrt::hresult_invalid_argument(L"The production service uses its protected machine data directory.");
            CheckNoReparse(Root);
        }
        void Initialize() const
        {
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0 && !Fs::exists(Root.parent_path())) CreateProtectedDirectory(Root.parent_path());
            if (!Fs::exists(Root.parent_path())) throw winrt::hresult_invalid_argument(L"The service directory parent does not exist.");
            winrt::handle ParentGuard;
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0) ParentGuard = RequireProtectedStorage(Root.parent_path());
            winrt::handle RootGuard;
            if (Fs::exists(Root)) RootGuard = RequireProtectedStorage(Root);
            if (Fs::exists(Root) && !Fs::is_empty(Root) && !Fs::exists(Root / L"service.json"))
                throw winrt::hresult_invalid_argument(L"The directory contains unrelated files.");
            auto Marker = Root / L"service.json";
            if (Fs::exists(Marker)) Check();
            CreateProtectedDirectory(Root);
            if (!RootGuard) RootGuard = RequireProtectedStorage(Root);
            if (!Fs::exists(Marker)) { ::WriteAllTextToUtf8TextFile(Marker.wstring(), Json{{"Version", 1}, {"ServiceName", winrt::to_string(Name)}}.dump(2)); Protect(Marker); }
            Edit([](Json&) {});
        }
        winrt::handle Check() const
        {
            winrt::handle ParentGuard;
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0) ParentGuard = RequireProtectedStorage(Root.parent_path());
            auto Guard = RequireProtectedStorage(Root);
            auto MarkerGuard = RequireProtectedStorage(Root / L"service.json");
            auto Marker = Json::parse(NanaBox::RuntimeStorage::ReadProtectedText(Root / L"service.json", 65536));
            if (Marker.value("Version", 0) != 1 || Marker.value("ServiceName", "") != winrt::to_string(Name))
                throw winrt::hresult_access_denied(L"Runtime service data belongs to another instance.");
            return Guard;
        }
        Json Edit(std::function<void(Json&)> const& Change, bool CreateIfMissing = true, DWORD Timeout = 30000,
            std::function<void()> const& AfterCommit = {}) const
        {
            auto DirectoryGuard = Check();
            Descriptor Security; auto Attributes = Security.Attributes();
            auto Pipe = NanaBox::RuntimeControlPipe(Root.wstring());
            auto LockName = L"Global\\NanaBox.Runtime.Catalog." + Pipe.substr(Pipe.find_last_of(L'.') + 1);
            winrt::handle Lock(::CreateMutexW(&Attributes, FALSE, LockName.c_str()));
            winrt::check_pointer(Lock.get());
            auto Wait = ::WaitForSingleObject(Lock.get(), Timeout);
            if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            auto Unlock = Mile::ScopeExitTaskHandler([&]() { ::ReleaseMutex(Lock.get()); });
            auto File = Root / L"catalog.json";
            std::string Expected;
            Json Data = {{"Version", 1}, {"Machines", Json::array()}};
            bool Exists = Fs::exists(File);
            if (!Exists && !CreateIfMissing) throw winrt::hresult_access_denied(L"The runtime catalog is missing.");
            if (Exists) { auto FileGuard = RequireProtectedStorage(File); Expected = NanaBox::RuntimeStorage::ReadProtectedText(File, 16 * 1024 * 1024); Data = Json::parse(Expected); }
            if (Data.value("Version", 0) != 1 || !Data.at("Machines").is_array()) throw winrt::hresult_invalid_argument(L"Invalid runtime catalog.");
            auto Before = Data.dump(); Change(Data);
            if (!Exists || Data.dump() != Before)
            {
                auto Serialized = Data.dump(2);
                // The reader's limit includes the UTF-8 BOM emitted by the
                // writer. Never publish a catalog that the next edit cannot read.
                if (Serialized.size() > 16 * 1024 * 1024 - 3)
                    throw winrt::hresult_invalid_argument(L"The runtime catalog exceeds its storage limit.");
                ::WriteAllTextToUtf8TextFile(File.wstring(), Serialized, Exists ? &Expected : nullptr);
                Protect(File);
            }
            if (AfterCommit) AfterCommit();
            return Data;
        }
        void Patch(std::string const& Id, std::function<void(Json&)> const& Change) const
        {
            Edit([&](Json& Data) { for (auto& Vm : Data["Machines"]) if (Vm.at("Id") == Id) { RequireNoPersistedDelegatedColdStart(Vm); Change(Vm); break; } });
        }
    };
    ServiceHandle OpenManager(DWORD Access)
    {
        ServiceHandle Result(::OpenSCManagerW(nullptr, nullptr, Access)); winrt::check_pointer(Result.get()); return Result;
    }
    Fs::path ValidateServiceRegistration(Catalog const& Store, SC_HANDLE Service);
    ServiceHandle OpenService(Catalog const& Store, DWORD Access)
    {
        auto Manager = OpenManager(SC_MANAGER_CONNECT);
        ServiceHandle Result(::OpenServiceW(Manager.get(), Store.Name.c_str(), Access | SERVICE_QUERY_CONFIG));
        winrt::check_pointer(Result.get());
        ValidateServiceRegistration(Store, Result.get());
        return Result;
    }
    void Wake(Catalog const& Store)
    {
        auto Service = OpenService(Store, SERVICE_START | SERVICE_USER_DEFINED_CONTROL | SERVICE_QUERY_STATUS);
        SERVICE_STATUS Status{};
        if (!::ControlService(Service.get(), WakeControl, &Status))
        {
            auto Error = ::GetLastError();
            if (Error == ERROR_SERVICE_CANNOT_ACCEPT_CTRL) return;
            if (Error != ERROR_SERVICE_NOT_ACTIVE) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            if (!::StartServiceW(Service.get(), 0, nullptr) && ::GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) winrt::throw_last_error();
        }
    }
    Fs::path ValidateServiceRegistration(Catalog const& Store, SC_HANDLE Service)
    {
        DWORD Bytes = 0;
        if (::QueryServiceConfigW(Service, nullptr, 0, &Bytes) || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
            Bytes < sizeof(QUERY_SERVICE_CONFIGW) || Bytes > 65536)
            throw winrt::hresult_access_denied(L"Cannot verify the existing runtime service registration.");
        std::vector<BYTE> Buffer(Bytes);
        auto Configuration = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Buffer.data());
        winrt::check_bool(::QueryServiceConfigW(Service, Configuration, Bytes, &Bytes));
        if (!Configuration->lpBinaryPathName || !*Configuration->lpBinaryPathName)
            throw winrt::hresult_access_denied(L"The runtime service executable is missing.");
        if (Configuration->dwServiceType != SERVICE_WIN32_OWN_PROCESS || !Configuration->lpServiceStartName ||
            (::_wcsicmp(Configuration->lpServiceStartName, L"LocalSystem") &&
             ::_wcsicmp(Configuration->lpServiceStartName, L"NT AUTHORITY\\SYSTEM")))
            throw winrt::hresult_access_denied(L"The runtime service name belongs to a different service registration.");
        int Count = 0;
        auto Arguments = ::CommandLineToArgvW(Configuration->lpBinaryPathName, &Count);
        winrt::check_pointer(Arguments);
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Arguments); });
        if (Count != 4 || ::wcscmp(Arguments[1], L"--runtime-service") ||
            !Fs::path(Arguments[0]).is_absolute() || !Fs::path(Arguments[2]).is_absolute() ||
            ::_wcsicmp(::GetAbsolutePath(Arguments[2]).c_str(), Store.Root.c_str()) ||
            ::_wcsicmp(Arguments[3], Store.Name.c_str()))
            throw winrt::hresult_access_denied(L"The existing runtime service does not belong to this installation.");
        Fs::path Image(::GetAbsolutePath(Arguments[0]));
        auto HostName = Image.parent_path().filename().wstring();
        if (::_wcsicmp(Image.filename().c_str(), L"NanaBox.exe") ||
            ::_wcsicmp(Image.parent_path().parent_path().c_str(), Store.Root.c_str()) ||
            HostName.rfind(L"Host-", 0) != 0)
            throw winrt::hresult_access_denied(L"The existing runtime service executable is outside this installation.");
        try { if (winrt::guid(std::wstring_view(HostName).substr(5)) == winrt::guid{}) throw winrt::hresult_invalid_argument(); }
        catch (...) { throw winrt::hresult_access_denied(L"The existing runtime service host identity is invalid."); }
        auto DirectoryGuard = Store.Check();
        auto HostGuard = RequireProtectedStorage(Image.parent_path());
        auto ImageGuard = RequireProtectedStorage(Image);
        return Image;
    }
    SERVICE_STATUS_PROCESS ServiceState(SC_HANDLE service)
    {
        SERVICE_STATUS_PROCESS state{};DWORD bytes=0;
        winrt::check_bool(::QueryServiceStatusEx(service,SC_STATUS_PROCESS_INFO,
            reinterpret_cast<BYTE*>(&state),sizeof(state),&bytes));
        return state;
    }
    void WaitForServiceState(SC_HANDLE service,DWORD desired,ULONGLONG deadline)
    {
        for(;;)
        {
            auto state=ServiceState(service);
            if(state.dwCurrentState==desired)return;
            if(desired==SERVICE_RUNNING&&state.dwCurrentState==SERVICE_STOPPED)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(state.dwWin32ExitCode?state.dwWin32ExitCode:ERROR_SERVICE_NOT_ACTIVE),
                    L"The runtime service stopped before startup completed.");
            if(::GetTickCount64()>=deadline)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                    L"The runtime service did not reach the requested state; its registration and data were retained.");
            ::Sleep(250);
        }
    }
    void StopForUpgrade(Catalog const& store)
    {
        auto service=OpenService(store,SERVICE_STOP|SERVICE_QUERY_STATUS);
        auto state=ServiceState(service.get());
        if(state.dwCurrentState==SERVICE_STOPPED)return;
        if(state.dwCurrentState!=SERVICE_RUNNING&&state.dwCurrentState!=SERVICE_STOP_PENDING)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_CANNOT_ACCEPT_CTRL),
                L"Wait for the runtime service transition before upgrading.");
        if(state.dwCurrentState==SERVICE_RUNNING)
        {
            SERVICE_STATUS ignored{};
            if(!::ControlService(service.get(),SERVICE_CONTROL_STOP,&ignored)&&::GetLastError()!=ERROR_SERVICE_NOT_ACTIVE)
                winrt::throw_last_error();
        }
        // The service applies each managed VM's configured stop policy. Never
        // kill the owner or replace its executable while that work is pending.
        WaitForServiceState(service.get(),SERVICE_STOPPED,::GetTickCount64()+670000);
    }
    // Only this fixed, optional host sidecar may be added to the runtime host.
    // The administrator selects the source through the existing install flow.
    // Copy the same stable handle inspected here, then protect the destination;
    // source package directories need not have private runtime-storage ACLs.
    void CopyOCIHostSidecar(Fs::path const& SourceDirectory, Fs::path const& Host)
    {
        auto Input = SourceDirectory / L"NanaBox.OciLayerImport.exe";
        auto Attributes = ::GetFileAttributesW(Input.c_str());
        if (Attributes == INVALID_FILE_ATTRIBUTES)
        {
            auto Error = ::GetLastError();
            if (Error == ERROR_FILE_NOT_FOUND) return; // Old packages omit OCI support.
            winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
        }
        // Require an ordinary fixed-volume source with stable, non-link parents.
        auto Expected = NanaBox::CheckpointArtifacts::Canonical(winrt::to_string(Input.wstring()));
        std::vector<winrt::handle> SourceParents;
        for (auto Directory = Input.parent_path(); !Directory.empty();)
        {
            winrt::handle Parent(::CreateFileW(Directory.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (Parent.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO Tag{};
            winrt::check_bool(::GetFileInformationByHandleEx(Parent.get(), FileAttributeTagInfo, &Tag, sizeof(Tag)));
            if (!(Tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (Tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied();
            SourceParents.push_back(std::move(Parent));
            if (SourceParents.size() > 128) throw winrt::hresult_invalid_argument();
            auto Next = Directory.parent_path(); if (Next == Directory) break; Directory = std::move(Next);
        }
        winrt::handle File(::CreateFileW(Input.c_str(), GENERIC_READ | READ_CONTROL | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (File.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_STANDARD_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Information, sizeof(Information)));
        if (Information.Directory || Information.DeletePending || Information.NumberOfLinks != 1)
            throw winrt::hresult_access_denied();
        auto SourceStamp = NanaBox::CheckpointArtifacts::Inspect(File.get());
        std::vector<wchar_t> FinalPath(32768);
        auto Count = ::GetFinalPathNameByHandleW(File.get(), FinalPath.data(), static_cast<DWORD>(FinalPath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!Count || Count >= FinalPath.size()) winrt::throw_last_error();
        auto Actual = std::wstring(FinalPath.data(), Count);
        if (Actual.rfind(L"\\\\?\\", 0) == 0) Actual.erase(0, 4);
        if (::_wcsicmp(Actual.c_str(), Expected.c_str())) throw winrt::hresult_access_denied();
        auto ReadAt = [&](LONGLONG Offset, void* Buffer, DWORD Bytes)
        {
            if (Offset < 0 || Offset > Information.EndOfFile.QuadPart || static_cast<LONGLONG>(Bytes) > Information.EndOfFile.QuadPart - Offset)
                throw winrt::hresult_invalid_argument(L"The OCI host sidecar has an invalid PE header.");
            LARGE_INTEGER Position{}; Position.QuadPart = Offset;
            winrt::check_bool(::SetFilePointerEx(File.get(), Position, nullptr, FILE_BEGIN));
            DWORD Read = 0; winrt::check_bool(::ReadFile(File.get(), Buffer, Bytes, &Read, nullptr));
            if (Read != Bytes) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));
        };
        IMAGE_DOS_HEADER Dos{}; ReadAt(0, &Dos, sizeof(Dos));
        if (Dos.e_magic != IMAGE_DOS_SIGNATURE || Dos.e_lfanew < static_cast<LONG>(sizeof(Dos)) || Dos.e_lfanew > 1024 * 1024)
            throw winrt::hresult_invalid_argument(L"The OCI host sidecar has an invalid PE header.");
        DWORD Signature = 0; ReadAt(Dos.e_lfanew, &Signature, sizeof(Signature));
        IMAGE_FILE_HEADER Header{}; ReadAt(static_cast<LONGLONG>(Dos.e_lfanew) + sizeof(Signature), &Header, sizeof(Header));
#if defined(_M_ARM64)
        constexpr WORD Machine = IMAGE_FILE_MACHINE_ARM64;
#else
        constexpr WORD Machine = IMAGE_FILE_MACHINE_AMD64;
#endif
        if (Signature != IMAGE_NT_SIGNATURE || Header.Machine != Machine ||
            !(Header.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) || (Header.Characteristics & IMAGE_FILE_DLL))
            throw winrt::hresult_invalid_argument(L"The OCI host sidecar does not match the native host architecture.");
        LARGE_INTEGER Start{}; winrt::check_bool(::SetFilePointerEx(File.get(), Start, nullptr, FILE_BEGIN));
        auto Output = Host / L"NanaBox.OciLayerImport.exe";
        Descriptor Security; auto SecurityAttributes = Security.Attributes();
        winrt::handle Destination(::CreateFileW(Output.c_str(), GENERIC_WRITE, 0, &SecurityAttributes,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (Destination.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        BYTE Buffer[65536]; LONGLONG Copied = 0;
        for (;;)
        {
            DWORD Read = 0; winrt::check_bool(::ReadFile(File.get(), Buffer, sizeof(Buffer), &Read, nullptr));
            if (!Read) break;
            DWORD Written = 0; winrt::check_bool(::WriteFile(Destination.get(), Buffer, Read, &Written, nullptr));
            if (Written != Read) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
            Copied += Written;
        }
        auto After = NanaBox::CheckpointArtifacts::Inspect(File.get());
        if (Copied != Information.EndOfFile.QuadPart || After.Identity != SourceStamp.Identity ||
            After.Length != SourceStamp.Length || After.Write != SourceStamp.Write || After.Change != SourceStamp.Change)
            throw winrt::hresult_access_denied();
        winrt::check_bool(::FlushFileBuffers(Destination.get())); Destination.close();
        Protect(Output);
        auto OutputPin = RequireProtectedStorage(Output);
    }
    void Install(Catalog const& Store)
    {
        // Inspect an existing registration before creating machine data or
        // copying executable files. Never reconfigure a foreign same-name service.
        {
            auto Manager = OpenManager(SC_MANAGER_CONNECT);
            ServiceHandle Existing(::OpenServiceW(Manager.get(), Store.Name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS));
            if (Existing)
            {
                ValidateServiceRegistration(Store, Existing.get());
                if(ServiceState(Existing.get()).dwCurrentState!=SERVICE_STOPPED)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_ALREADY_RUNNING),
                        L"The runtime service is active. Use the confirmed Upgrade operation, or stop it before installing an update.");
            }
            else if (::GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) winrt::throw_last_error();
        }
        Store.Initialize();
        GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
        auto Host = Store.Root / (L"Host-" + std::wstring(::FromGuid(Id).c_str()));
        CreateProtectedDirectory(Host);
        Fs::path Source(::GetCurrentProcessModulePath());
        for (auto Filename : {L"NanaBox.exe", L"NanaBox.DesktopHost.exe", L"resources.pri", L"Mile.Xaml.Styles.SunValley.xbf"})
        {
            auto Input = Source.parent_path() / Filename;
            if (Fs::exists(Input)) { auto Output = Host / Filename; winrt::check_bool(::CopyFileW(Input.c_str(), Output.c_str(), TRUE)); Protect(Output); }
            else if (std::wstring_view(Filename) == L"NanaBox.exe" || std::wstring_view(Filename) == L"NanaBox.DesktopHost.exe")
                throw winrt::hresult_invalid_argument(L"NanaBox.exe and NanaBox.DesktopHost.exe are required to install the service.");
        }
        CopyOCIHostSidecar(Source.parent_path(), Host);
        auto Command = ::QuoteCommandLineArgument((Host / L"NanaBox.exe").wstring()) + L" --runtime-service " +
            ::QuoteCommandLineArgument(Store.Root.wstring()) + L" " + ::QuoteCommandLineArgument(Store.Name);
        auto Manager = OpenManager(SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
        auto DisplayName = L"NanaBox Virtual Machine Runtime (" + Store.Name + L")";
        ServiceHandle Service(::CreateServiceW(Manager.get(), Store.Name.c_str(), DisplayName.c_str(),
            SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_QUERY_STATUS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
            Command.c_str(), nullptr, nullptr, L"vmcompute\0", nullptr, nullptr));
        if (!Service)
        {
            auto Error = ::GetLastError();
            if (Error != ERROR_SERVICE_EXISTS) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            Service.attach(::OpenServiceW(Manager.get(), Store.Name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_QUERY_STATUS));
            winrt::check_pointer(Service.get());
            ValidateServiceRegistration(Store, Service.get());
            if(ServiceState(Service.get()).dwCurrentState!=SERVICE_STOPPED)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_ALREADY_RUNNING), L"The runtime service started during installation; its executable was not changed.");
            winrt::check_bool(::ChangeServiceConfigW(Service.get(), SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                Command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr));
        }
        // Let the DHCP inbound rule identify this service across executable
        // version directories. This adds an identity, not a restricted token.
        SERVICE_SID_INFO ServiceIdentity{SERVICE_SID_TYPE_UNRESTRICTED};
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_SERVICE_SID_INFO, &ServiceIdentity));
        SC_ACTION RecoveryActions[]{{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 30000}};
        SERVICE_FAILURE_ACTIONSW Recovery{};
        Recovery.dwResetPeriod = 86400; Recovery.cActions = ARRAYSIZE(RecoveryActions); Recovery.lpsaActions = RecoveryActions;
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_FAILURE_ACTIONS, &Recovery));
        SERVICE_FAILURE_ACTIONS_FLAG FailureFlag{TRUE};
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &FailureFlag));
        SERVICE_PRESHUTDOWN_INFO Shutdown{660000};
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_PRESHUTDOWN_INFO, &Shutdown));
        winrt::check_bool(::StartServiceW(Service.get(), 0, nullptr));
        WaitForServiceState(Service.get(),SERVICE_RUNNING,::GetTickCount64()+60000);
        auto state=ServiceState(Service.get());
        winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,state.dwProcessId));
        winrt::check_pointer(process.get());
        std::wstring image(32768,L'\0');DWORD length=static_cast<DWORD>(image.size());
        winrt::check_bool(::QueryFullProcessImageNameW(process.get(),0,image.data(),&length));image.resize(length);
        auto expected=Host/L"NanaBox.exe";
        auto current=ServiceState(Service.get());
        if(current.dwCurrentState!=SERVICE_RUNNING||current.dwProcessId!=state.dwProcessId||
            ::WaitForSingleObject(process.get(),0)!=WAIT_TIMEOUT||::_wcsicmp(image.c_str(),expected.c_str()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The running runtime service does not match the newly installed executable.");
    }

    struct Context
    {
        Catalog Store;
        SERVICE_STATUS_HANDLE Handle = nullptr;
        SERVICE_STATUS Status{};
        std::mutex StatusMutex;
        winrt::handle Changed{::CreateEventW(nullptr, FALSE, FALSE, nullptr)};
        winrt::handle Stopping{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::atomic<DWORD> StopReason{0};
        explicit Context(std::wstring const& Root, std::wstring const& Name) : Store(Root, Name)
        { if (!Changed || !Stopping) winrt::throw_last_error(); }
        void Report(DWORD State, DWORD Error = 0)
        {
            std::lock_guard Lock(StatusMutex);
            Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS; Status.dwCurrentState = State;
            Status.dwControlsAccepted = State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_PRESHUTDOWN : 0;
            Status.dwWin32ExitCode = Error;
            Status.dwWaitHint = State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING ? 30000 : 0;
            Status.dwCheckPoint = Status.dwWaitHint ? Status.dwCheckPoint + 1 : 0;
            ::SetServiceStatus(Handle, &Status);
        }
    };
    Context* Active = nullptr;
    struct PendingHcsTermination
    {
        NanaBox::HcsSystem System;
        NanaBox::HcsWorkflows::Operation Operation;
    };
    struct Worker
    {
        Json Profile;
        winrt::handle Process, Ready;
        // Only freshly launched workers have a known boundary in the append-only log.
        winrt::handle StartupLog;
        LONGLONG StartupLogOffset = 0;
        bool ReadyReported = false;
        Json LastOwnerStatus;
        std::unique_ptr<PendingHcsTermination> PendingTermination;
        // This proof belongs to the process that observed the native result.
        // An adopted worker with only a durable target starts with no retry authority.
        bool TerminationFailedDefinitively = false;
        bool HcsTerminationConfirmed = false;
    };
    bool Alive(Worker const& Vm) { return Vm.Process && ::WaitForSingleObject(Vm.Process.get(), 0) == WAIT_TIMEOUT; }
    std::string WorkerFailure(Worker const& Vm, DWORD Exit)
    {
        if (!Vm.StartupLog) return {};
        constexpr LONGLONG Limit = 64 * 1024;
        LARGE_INTEGER Size{};
        if (!::GetFileSizeEx(Vm.StartupLog.get(), &Size) || Size.QuadPart <= Vm.StartupLogOffset) return {};
        LARGE_INTEGER Start{};
        Start.QuadPart = (std::max)(Vm.StartupLogOffset, Size.QuadPart - Limit);
        if (!::SetFilePointerEx(Vm.StartupLog.get(), Start, nullptr, FILE_BEGIN)) return {};
        std::string Text(static_cast<std::size_t>(Size.QuadPart - Start.QuadPart), '\0');
        DWORD Read = 0;
        if (!::ReadFile(Vm.StartupLog.get(), Text.data(), static_cast<DWORD>(Text.size()), &Read, nullptr)) return {};
        Text.resize(Read);
        char Marker[64]{};
        ::sprintf_s(Marker, "Runtime worker failed: 0x%08lX ", Exit);
        std::size_t Position = 0;
        while ((Position = Text.find(Marker, Position)) != std::string::npos)
        {
            // A bounded tail may start in the middle of an older line.
            if ((Position == 0 && Start.QuadPart == Vm.StartupLogOffset) ||
                (Position > 0 && Text[Position - 1] == '\n'))
            {
                auto Begin = Position + std::char_traits<char>::length(Marker);
                auto End = (std::min)(Text.size(), Begin + 4096);
                // Keep multiline diagnostics, including the affected resource IDs.
                // If capped, exclude the entire UTF-8 character crossing the boundary.
                while (End < Text.size() && End > Begin &&
                    (static_cast<unsigned char>(Text[End]) & 0xC0) == 0x80) --End;
                while (End > Begin && (Text[End - 1] == '\r' || Text[End - 1] == '\n')) --End;
                if (End > Begin)
                {
                    auto Detail = Text.substr(Begin, End - Begin);
                    auto Length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Detail.data(),
                        static_cast<int>(Detail.size()), nullptr, 0);
                    if (Length > 0)
                    {
                        std::wstring Wide(static_cast<std::size_t>(Length), L'\0');
                        if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Detail.data(),
                            static_cast<int>(Detail.size()), Wide.data(), Length) == Length &&
                            std::none_of(Wide.begin(), Wide.end(), [](wchar_t Ch)
                            { return (Ch < 0x20 && Ch != L'\t' && Ch != L'\r' && Ch != L'\n') ||
                                (Ch >= 0x7F && Ch <= 0x9F); }))
                            return std::string(Marker + std::char_traits<char>::length("Runtime worker failed: ")) + Detail;
                    }
                }
            }
            ++Position;
        }
        return {};
    }
    Json Control(Worker const& Vm, std::string const& Command, DWORD Timeout, Json* OwnerStatus = nullptr)
    {
        if (!Alive(Vm)) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED));
        auto Deadline = ::GetTickCount64() + Timeout;
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &User));
        auto Time = (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
        NanaBox::RuntimeControlOwner Owner{::GetProcessId(Vm.Process.get()), Time};
        auto Remaining = [&]() -> DWORD
        {
            auto Now = ::GetTickCount64();
            if (Now >= Deadline) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            return static_cast<DWORD>(Deadline - Now);
        };
        auto Path = winrt::to_hstring(Vm.Profile.at("SnapshotPath").get<std::string>());
        auto Call = [&](Json const& Request, DWORD Budget)
        {
            auto Reply = NanaBox::RequestRuntimeControlFromOwner(Path.c_str(), Request, Owner, Budget);
            if (!Reply.at("Success").get<bool>()) NanaBox::RuntimeErrors::ThrowResponse(Reply);
            return Reply;
        };
        // Discover the current generation without authorizing a mutation. Pin
        // it to the worker process we launched or adopted before sending work.
        Json Status;
        try { Status = Call({{"Version", 1}, {"Command", "Status"}}, Remaining()); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            throw winrt::hresult_error(Error.code(), winrt::hstring(
                std::wstring(L"Runtime owner identity query failed before sending the power command: ") + Error.message().c_str()));
        }
        auto Identity = NanaBox::RuntimeInstanceFromStatus(Status);
        if (Identity.at("ProcessId").get<DWORD>() != ::GetProcessId(Vm.Process.get()) ||
            Identity.at("ProcessCreationTime").get<std::uint64_t>() != Time)
            throw winrt::hresult_access_denied();
        if (OwnerStatus) *OwnerStatus = Status;
        if (Command == "Status") return Status;
        try { return Call({{"Version", 1}, {"Command", Command}, {"ExpectedInstance", Identity}}, Remaining()); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            throw winrt::hresult_error(Error.code(), winrt::hstring(
                std::wstring(L"Runtime command acknowledgement failed; its outcome may be unconfirmed: ") + Error.message().c_str()));
        }
    }
    void ValidateColdStartCatalog(Catalog const& store)
    {
        NanaBox::DelegatedColdStart::StoragePin catalog(store.Root / L"catalog.json", false);
        // The root remains pinned by the caller. Do not retain a no-delete
        // leaf handle through the catalog's protected atomic replacement.
    }
    std::uint64_t ColdStartUnix();
    std::string ColdStartDigest(std::string const& bytes);
    SERVICE_STATUS_PROCESS ColdStartService(Catalog const& store);
    Fs::path ColdStartPath(Catalog const& store, Json const& row, std::string const& id);
    Json& ColdStartFindRegistration(Json& data, std::string const& id)
    {
        Json* result = nullptr;
        for (auto& row : data.at("Machines")) if (row.at("Id") == id)
        {
            if (result) throw winrt::hresult_access_denied();
            result = &row;
        }
        if (!result) throw winrt::hresult_access_denied();
        return *result;
    }

    using ColdLaunchWitness = NanaBox::ManagedColdStartRecovery::Witness;
    using ColdLaunchStage = NanaBox::ManagedColdStartRecovery::Stage;
    using ColdLaunchResolution = NanaBox::ManagedColdStartRecovery::Resolution;

    Json ColdLaunchRecord(ColdLaunchWitness const& witness)
    {
        return {{"Ticket", witness.Ticket}, {"Ready", witness.Ready}, {"Sequence", witness.Sequence},
            {"Pid", witness.Pid}, {"CreationTime", witness.Creation},
            {"Stage", static_cast<unsigned>(witness.Phase)}};
    }

    ColdLaunchWitness ReadColdLaunchRecord(Json const& row)
    {
        using namespace NanaBox::ManagedPowerDelegation;
        auto const& evidence = row.at("DelegatedLaunch");
        Fields(evidence, {"Ticket", "Ready", "Sequence", "Pid", "CreationTime", "Stage"});
        auto stage = Number(evidence.at("Stage"));
        if (stage > static_cast<unsigned>(ColdLaunchStage::Spawned))
            throw winrt::hresult_access_denied();
        return {static_cast<ColdLaunchStage>(stage), evidence.at("Ticket").get<std::string>(),
            evidence.at("Ready").get<std::string>(), Number(evidence.at("Sequence")),
            Number(evidence.at("Pid")), Number(evidence.at("CreationTime"))};
    }

    void ClearKnownUnspawnedColdLaunch(Json& row)
    {
        row.erase("DelegatedStart");
        row.erase("DelegatedLaunch");
        row.erase("ReadyEvent");
        row.erase("CreationTime");
        row.erase("ImagePath");
        row["PendingAction"] = "";
        row["ProcessId"] = 0;
        row["Phase"] = "Stopped";
        row["LastError"] = "Delegated cold-start worker was not created.";
    }

    Worker Launch(Catalog const& Store, Json const& Profile, ColdLaunchWitness* delegated = nullptr)
    {
        Worker Vm; Vm.Profile = Profile;
        auto DelegatedTicket = delegated ? delegated->Ticket : std::string();
        GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
        auto ReadyName = L"Global\\NanaBox.Runtime.Ready." + std::wstring(::FromGuid(Id).c_str());
        Descriptor Security; auto Attributes = Security.Attributes();
        if (delegated) ::SetLastError(ERROR_SUCCESS);
        auto ready = ::CreateEventW(&Attributes, TRUE, FALSE, ReadyName.c_str());
        auto readyError = ::GetLastError();
        Vm.Ready.attach(ready); winrt::check_pointer(Vm.Ready.get());
        if (delegated && readyError == ERROR_ALREADY_EXISTS)
            throw winrt::hresult_access_denied(L"The delegated worker readiness name already exists.");
        if (delegated) delegated->Ready = winrt::to_string(ReadyName);
        auto Image = ::GetCurrentProcessModulePath();
        auto Directory = winrt::to_hstring(Profile.at("WorkingDirectory").get<std::string>());
        auto Command = ::QuoteCommandLineArgument(Image) + L" --runtime-worker " +
            ::QuoteCommandLineArgument(winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>()).c_str()) + L" " +
            ::QuoteCommandLineArgument(Directory.c_str()) + L" " + ::QuoteCommandLineArgument(ReadyName);
        std::string desktopSid;
        // Persist the unique readiness identity before spawning. A supervisor
        // crash between CreateProcess and PID publication is still recoverable.
        Store.Patch(Profile.at("Id").get<std::string>(), [&](Json& Entry)
        {
            desktopSid = Entry.value("SerialDesktopSid", std::string());
            Entry["ReadyEvent"] = winrt::to_string(ReadyName); Entry["Phase"] = "Starting"; Entry["ProcessId"] = 0;
            if (delegated) Entry["DelegatedLaunch"] = ColdLaunchRecord(*delegated);
        });
        if (!desktopSid.empty() || !DelegatedTicket.empty()) Command += L" " + ::QuoteCommandLineArgument(
            winrt::to_hstring(desktopSid).c_str());
        if (!DelegatedTicket.empty()) Command += L" " + ::QuoteCommandLineArgument(winrt::to_hstring(DelegatedTicket).c_str());
        SECURITY_ATTRIBUTES Inheritable{sizeof(Inheritable), nullptr, TRUE};
        auto LogPath = Store.Root / (L"worker-" + std::wstring(winrt::to_hstring(Profile.at("Id").get<std::string>())) + L".log");
        CheckNoReparse(LogPath);
        winrt::handle ExistingLogGuard;
        if (Fs::exists(LogPath)) ExistingLogGuard = RequireProtectedStorage(LogPath);
        winrt::handle Log(::CreateFileW(LogPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &Inheritable, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        winrt::handle Input(::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &Inheritable, OPEN_EXISTING, 0, nullptr));
        if (Log.get() == INVALID_HANDLE_VALUE || Input.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        // Keep the same file open without sharing deletion, rather than reopening a
        // path after exit. Diagnostic capture is best-effort and cannot block launch.
        winrt::handle StartupLog(::CreateFileW(LogPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        LARGE_INTEGER LogSize{};
        if (StartupLog.get() != INVALID_HANDLE_VALUE && ::GetFileSizeEx(StartupLog.get(), &LogSize))
        {
            Vm.StartupLog = std::move(StartupLog);
            Vm.StartupLogOffset = LogSize.QuadPart;
        }
        SIZE_T Bytes = 0; ::InitializeProcThreadAttributeList(nullptr, 1, 0, &Bytes);
        std::vector<unsigned char> Storage(Bytes);
        auto AttributesList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
        winrt::check_bool(::InitializeProcThreadAttributeList(AttributesList, 1, 0, &Bytes));
        auto DeleteAttributes = Mile::ScopeExitTaskHandler([&]() { ::DeleteProcThreadAttributeList(AttributesList); });
        HANDLE Handles[]{Log.get(), Input.get()};
        winrt::check_bool(::UpdateProcThreadAttribute(AttributesList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, Handles, sizeof(Handles), nullptr, nullptr));
        STARTUPINFOEXW Startup{}; Startup.StartupInfo.cb = sizeof(Startup);
        Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        Startup.StartupInfo.hStdInput = Input.get(); Startup.StartupInfo.hStdOutput = Log.get(); Startup.StartupInfo.hStdError = Log.get();
        Startup.lpAttributeList = AttributesList;
        PROCESS_INFORMATION Child{};
        auto imageDirectory = Fs::path(Image).parent_path();
        if (delegated)
        {
            auto invoking = *delegated;
            invoking.Phase = ColdLaunchStage::Invoking;
            Store.Patch(Profile.at("Id").get<std::string>(), [&](Json& entry)
            { entry["DelegatedLaunch"] = ColdLaunchRecord(invoking); });
            delegated->Phase = ColdLaunchStage::Invoking;
        }
        if (!::CreateProcessW(Image.c_str(), Command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, imageDirectory.c_str(), &Startup.StartupInfo, &Child))
        {
            auto error = ::GetLastError();
            if (delegated) delegated->Phase = ColdLaunchStage::Rejected;
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        Vm.Process.attach(Child.hProcess); ::CloseHandle(Child.hThread);
        if (delegated)
        {
            delegated->Phase = ColdLaunchStage::Spawned;
            delegated->Pid = Child.dwProcessId;
        }
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &User));
        Vm.Profile["CreationTime"] = (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
        if (delegated)
        {
            delegated->Creation = Vm.Profile.at("CreationTime").get<std::uint64_t>();
            Store.Patch(Profile.at("Id").get<std::string>(), [&](Json& entry)
            { entry["DelegatedLaunch"] = ColdLaunchRecord(*delegated); });
        }
        Vm.Profile["ProcessId"] = Child.dwProcessId; Vm.Profile["ReadyEvent"] = winrt::to_string(ReadyName);
        Vm.Profile["ImagePath"] = winrt::to_string(Image);
        return Vm;
    }
    // Presence, even with malformed evidence, must never be interpreted as
    // absence or handed to an ordinary lifecycle path in this disabled build.
    bool PersistedDelegatedColdStart(Json const& row)
    {
        if (row.contains("DelegatedLaunch") || row.contains("DelegatedStart")) return true;
        auto action = row.find("PendingAction");
        return action != row.end() && *action == "DelegatedStart";
    }

    void RequireNoPersistedDelegatedColdStart(Json const& row)
    {
        if (PersistedDelegatedColdStart(row))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"This registration has disabled delegated cold-start evidence. Its state cannot be changed by this build.");
    }

    bool Adopt(Catalog const& Store, Json const& Profile, Worker& Vm,
        DWORD ProcessAccess = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE)
    {
        if (PersistedDelegatedColdStart(Profile)) return false;
        try
        {
            auto Snapshot = winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>());
            auto Pid = NanaBox::QueryRuntimeControlProcessId(Snapshot.c_str(), 250);
            winrt::handle Process(::OpenProcess(ProcessAccess, FALSE, Pid));
            if (!Process) return false;
            std::wstring Image(32768, L'\0'); DWORD Length = static_cast<DWORD>(Image.size());
            winrt::check_bool(::QueryFullProcessImageNameW(Process.get(), 0, Image.data(), &Length)); Image.resize(Length);
            auto Parent = Fs::path(Image).parent_path();
            if (::_wcsicmp(Parent.parent_path().c_str(), Store.Root.c_str()) != 0 || Parent.filename().wstring().rfind(L"Host-", 0) != 0 ||
                ::_wcsicmp(Fs::path(Image).filename().c_str(), L"NanaBox.exe") != 0) throw winrt::hresult_access_denied();
            CheckNoReparse(Image);
            Vm.Profile = Profile; Vm.Profile["ProcessId"] = Pid; Vm.Profile["ImagePath"] = winrt::to_string(Image);
            Vm.Process = std::move(Process);
            auto Event = winrt::to_hstring(Profile.value("ReadyEvent", ""));
            if (!Event.empty()) Vm.Ready.attach(::OpenEventW(SYNCHRONIZE, FALSE, Event.c_str()));
            if (Profile.contains("DelegatedLaunch"))
            {
                auto expected = ReadColdLaunchRecord(Profile);
                auto status = Control(Vm, "Status", 1000);
                ColdLaunchWitness observed{ColdLaunchStage::Spawned,
                    status.at("DelegatedLaunchTicket").get<std::string>(),
                    status.at("DelegatedLaunchReady").get<std::string>(), expected.Sequence,
                    status.at("ProcessId").get<std::uint64_t>(), status.at("ProcessCreationTime").get<std::uint64_t>()};
                if (!NanaBox::ManagedColdStartRecovery::MatchesOwner(expected, observed) || !Vm.Ready)
                    return false;
                Vm.Profile["CreationTime"] = observed.Creation;
            }
            if (!Vm.Ready)
            {
                Vm.Ready.attach(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                winrt::check_pointer(Vm.Ready.get());
                auto Status = Control(Vm, "Status", 1000);
                if (Status.at("ProcessId").get<DWORD>() != Pid) throw winrt::hresult_access_denied();
                winrt::check_bool(::SetEvent(Vm.Ready.get()));
            }
            return true;
        }
        catch (...) { return false; }
    }

    bool PossibleOwnedWorker(Json const& Profile)
    {
        auto Pid = Profile.value("ProcessId", 0UL);
        auto Created = Profile.value("CreationTime", 0ULL);
        if (Pid && Created)
        {
            winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
            if (Process && ::WaitForSingleObject(Process.get(), 0) == WAIT_TIMEOUT)
            {
                FILETIME Start{}, End{}, Kernel{}, User{};
                if (::GetProcessTimes(Process.get(), &Start, &End, &Kernel, &User) &&
                    ((static_cast<std::uint64_t>(Start.dwHighDateTime) << 32) | Start.dwLowDateTime) == Created) return true;
            }
        }
        auto EventName = winrt::to_hstring(Profile.value("ReadyEvent", ""));
        if (!EventName.empty())
        {
            winrt::handle Event(::OpenEventW(SYNCHRONIZE, FALSE, EventName.c_str()));
            if (Event) return true;
        }
        return false;
    }
    bool OwnedByAnotherFrontend(Json const& Profile)
    {
        auto Config = NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
            winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>()).c_str()));
        auto Name = NanaBox::RuntimeVmMutexName(Config.HcsIdentity.KernelName(Config.Name));
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, Name.c_str()));
        if (!Mutex) winrt::throw_last_error();
        auto Wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (Wait == WAIT_TIMEOUT) return true;
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_last_error();
        ::ReleaseMutex(Mutex.get()); return false;
    }

    template<class Configuration>
    void RequireHostedRuntimeIdentity(Configuration const& Config, Json const& Status);

    bool ConfirmForcedStop(Catalog const& Store, Json const& Profile)
    {
        auto Target = Profile.find("ForcedStopTarget");
        if (Target == Profile.end()) return true;
        auto Id = Profile.at("Id").get<std::string>();
        try
        {
            NanaBox::HcsNamespaceIdentity Scope{Target->at("NamespaceId").get<std::string>(), {}};
            auto KernelId = Target->at("KernelId").get<std::string>();
            // Legacy global identities use the exact registered name as their HCS ID.
            if (Scope.Scoped()) Scope.KernelId = KernelId;
            NanaBox::HcsStoppedOwnership Ownership(Scope, KernelId);
            Store.Patch(Id, [&](Json& Entry)
            {
                if (!Entry.contains("ForcedStopTarget") || Entry.at("ForcedStopTarget") != *Target)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                Entry.erase("ForcedStopTarget");
                Entry["ProcessId"] = 0;
                Entry["Phase"] = "Stopped";
            });
            return true;
        }
        catch (...)
        {
            // Retain the target and the error so later cycles can verify exact
            // absence even when the worker has exited or the service restarts.
            auto Error = Mile::WinRT::ToHResultError();
            Store.Patch(Id, [&](Json& Entry)
            {
                if (Entry.value("LastError", std::string()).empty())
                    Entry["LastError"] = "Forced stop is unconfirmed: " + winrt::to_string(Error.message());
            });
            return false;
        }
    }

    bool InconclusiveTerminationResult(HRESULT Result)
    {
        return Result == HCS_E_OPERATION_TIMEOUT || Result == HCS_E_OPERATION_PENDING ||
            Result == HRESULT_FROM_WIN32(WAIT_TIMEOUT) || Result == E_PENDING;
    }

    bool ObserveForcedTermination(Worker& Vm, ULONGLONG Deadline)
    {
        if (!Vm.PendingTermination) return true;
        auto Now = ::GetTickCount64();
        auto Timeout = Now < Deadline ? static_cast<DWORD>(Deadline - Now) : 0;
        NanaBox::HcsWorkflows::Document Document;
        auto Result = Vm.PendingTermination->Operation.Wait(Timeout, Document);
        if (InconclusiveTerminationResult(Result)) return false;
        Vm.PendingTermination.reset();
        Vm.HcsTerminationConfirmed = SUCCEEDED(Result) || Result == HCS_E_SYSTEM_NOT_FOUND ||
            Result == HCS_E_SYSTEM_ALREADY_STOPPED;
        if (FAILED(Result) && Result != HCS_E_SYSTEM_NOT_FOUND && Result != HCS_E_SYSTEM_ALREADY_STOPPED)
        {
            Vm.TerminationFailedDefinitively = true;
            winrt::check_hresult(Result);
        }
        return true;
    }

    bool ConfirmForcedWorkerExit(Catalog const& Store, Worker& Vm)
    {
        try
        {
            if (!ObserveForcedTermination(Vm, 0)) return false;
        }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            Store.Patch(Vm.Profile.at("Id").get<std::string>(), [&](Json& Entry)
            {
                Entry["LastError"] = "The native forced-stop operation failed (HRESULT " +
                    std::to_string(static_cast<std::uint32_t>(Error.code())) + "): " + winrt::to_string(Error.message());
            });
        }
        if (!ConfirmForcedStop(Store, Vm.Profile)) return false;
        Vm.Profile.erase("ForcedStopTarget");
        return true;
    }

    void TerminateWorkerHcs(Catalog const& Store, Worker& Vm, ULONGLONG Deadline)
    {
        // A recorded intent may already have reached HCS, even after service
        // restart. Only observe the tracked operation or prove exact absence.
        if (Vm.Profile.contains("ForcedStopTarget") && !Vm.TerminationFailedDefinitively) return;
        auto Id = Vm.Profile.at("Id").get<std::string>();
        (void)NanaBox::CanonicalNativeCheckpointId(Id);
        auto Snapshot = Store.Root / (std::wstring(winrt::to_hstring(Id)) + L".7b");
        if (::_wcsicmp(Snapshot.c_str(), winrt::to_hstring(Vm.Profile.at("SnapshotPath").get<std::string>()).c_str()))
            throw winrt::hresult_access_denied();
        auto SnapshotGuard = RequireProtectedStorage(Snapshot);
        auto Config = NanaBox::DeserializeConfiguration(NanaBox::RuntimeStorage::ReadProtectedText(Snapshot, 16 * 1024 * 1024));
        if (Config.Name != Vm.Profile.at("Name").get<std::string>())
            throw winrt::hresult_access_denied();

        auto const& Status = Vm.LastOwnerStatus;
        if (Status.is_null() || Status.value("RestartPending", false) ||
            Status.value("HcsMigrationTransition", false) || Status.value("HcsTemplateTransition", false))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY), L"The exact active HCS runtime could not be established.");

        auto Scope = Config.HcsIdentity;
        if (Config.WcowUtilityVm.Configured)
        {
            if (Vm.Profile.value("RuntimeRole", std::string()) != "WcowUtilityVm" ||
                Vm.Profile.at("WcowConfiguration") != Config.WcowUtilityVm.Describe())
                throw winrt::hresult_access_denied();
            RequireHostedRuntimeIdentity(Config, Status);
            Scope = NanaBox::HcsNamespaceIdentity::Parse(Status.at("HcsIdentity"));
        }
        else
            NanaBox::RequireRuntimeHcsIdentity(Config, Status);
        auto KernelId = Scope.KernelName(Config.Name);
        auto RuntimeId = NanaBox::CanonicalNativeCheckpointId(
            NanaBox::RuntimeInstanceFromStatus(Status).at("RuntimeId").get<std::string>());
        Json Target{{"NamespaceId", Scope.NamespaceId}, {"KernelId", KernelId}, {"RuntimeId", RuntimeId}};
        auto Previous = Vm.Profile.find("ForcedStopTarget");
        if (Previous != Vm.Profile.end() && *Previous != Target)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The retry must target the same managed HCS runtime.");

        // Hold the hosted dependency fence through the native stop submission.
        NanaBox::HcsLayers::Store HostedStore;
        NanaBox::HostedSystems::Dependencies::Read(HostedStore).RequireParentQuiescent(Id);
        NanaBox::HcsSystem System;
        auto Open = NanaBox::HcsNamespaceApi::Instance().Open(Scope.NamespaceId, KernelId, System.put());
        if (Open != HCS_E_SYSTEM_NOT_FOUND)
        {
            winrt::check_hresult(Open);
            NanaBox::HcsWorkflows::Operation Query;
            winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(), Query.get(), L"{}"));
            Query.MarkSubmitted();
            NanaBox::HcsWorkflows::Document Document;
            winrt::check_hresult(Query.Wait(5000, Document));
            auto Properties = Document.Parse();
            if (Properties.value("SystemType", std::string()) != "VirtualMachine" ||
                NanaBox::CanonicalNativeCheckpointId(Properties.at("RuntimeId").get<std::string>()) !=
                    NanaBox::CanonicalNativeCheckpointId(RuntimeId) ||
                (Properties.contains("Id") && Properties.at("Id") != KernelId) || !Alive(Vm))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                    L"The opened HCS instance differs from the managed worker's runtime.");
        }

        std::unique_ptr<PendingHcsTermination> Pending;
        if (Open != HCS_E_SYSTEM_NOT_FOUND)
        {
            Pending = std::make_unique<PendingHcsTermination>();
            Pending->System = std::move(System);
        }
        if (::GetTickCount64() >= Deadline) throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT);
        Store.Patch(Id, [&](Json& Entry)
        {
            if (Entry.at("SnapshotPath") != Vm.Profile.at("SnapshotPath") ||
                Entry.contains("ForcedStopTarget") != (Previous != Vm.Profile.end()) ||
                (Previous != Vm.Profile.end() && Entry.at("ForcedStopTarget") != Target))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Entry["ForcedStopTarget"] = Target;
            Entry["Phase"] = "Stopping";
        });
        Vm.Profile["ForcedStopTarget"] = std::move(Target);
        Vm.TerminationFailedDefinitively = false;
        Vm.HcsTerminationConfirmed = Open == HCS_E_SYSTEM_NOT_FOUND;
        if (!Pending) return;

        auto Result = ::HcsTerminateComputeSystem(Pending->System.get(), Pending->Operation.get(), nullptr);
        if (Result == HCS_E_SYSTEM_NOT_FOUND)
        {
            Vm.HcsTerminationConfirmed = true;
            return;
        }
        if (Result == HCS_E_SYSTEM_ALREADY_STOPPED)
        {
            Vm.HcsTerminationConfirmed = true;
            return;
        }
        if (FAILED(Result))
        {
            Vm.TerminationFailedDefinitively = !InconclusiveTerminationResult(Result);
            winrt::check_hresult(Result);
        }
        Pending->Operation.MarkSubmitted();
        Vm.PendingTermination = std::move(Pending);
        if (!ObserveForcedTermination(Vm, Deadline)) throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT);
    }

    bool Stop(Catalog const& Store, Worker& Vm, ULONGLONG ServiceDeadline = 0, std::string* ControlFailure = nullptr)
    {
        if (!Alive(Vm)) return ConfirmForcedWorkerExit(Store, Vm);
        auto const& Policy = Vm.Profile.at("Policy");
        auto Action = Policy.at("StopAction").get<std::string>();
        if (!Vm.Profile.contains("ForcedStopTarget"))
        {
            // Order: artifact/dependency lock precedes worker control. Child create
            // and guest mount submission must hold the same store lock throughout.
            {
                NanaBox::HcsLayers::Store HostedStore;
                NanaBox::HostedSystems::Dependencies::Read(HostedStore).RequireParentQuiescent(
                    Vm.Profile.at("Id").get<std::string>());
            }
            auto Deadline = ::GetTickCount64() + Policy.at("StopTimeoutSeconds").get<ULONGLONG>() * 1000;
            if (ServiceDeadline) Deadline = (std::min)(Deadline, ServiceDeadline);
            auto Command = Action == "TurnOff" ? "ForcePowerOff" : Action == "Save" ? "Save" : "Shutdown";
            auto Before = ::GetTickCount64();
            DWORD Remaining = Before >= Deadline ? 0 : static_cast<DWORD>(Deadline - Before);
            try { if (Remaining) Control(Vm, Command, Remaining, &Vm.LastOwnerStatus); }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                if (ControlFailure) *ControlFailure = "The stop request failed (HRESULT " +
                    std::to_string(static_cast<std::uint32_t>(Error.code())) + "): " + winrt::to_string(Error.message());
            }
            if (!Alive(Vm)) return ConfirmForcedWorkerExit(Store, Vm);
            auto Now = ::GetTickCount64();
            if (::WaitForSingleObject(Vm.Process.get(), Now >= Deadline ? 0 : static_cast<DWORD>(Deadline - Now)) == WAIT_OBJECT_0)
                return ConfirmForcedWorkerExit(Store, Vm);
        }
        if (Vm.Profile.contains("ForcedStopTarget") || Action == "TurnOff" || Policy.at("ForceOnTimeout").get<bool>())
        {
            try
            {
                // One bounded grace covers native termination and worker exit.
                auto Grace = ::GetTickCount64() + 30000;
                if (!Vm.Profile.contains("ForcedStopTarget") || Vm.TerminationFailedDefinitively)
                {
                    try { Vm.LastOwnerStatus = Control(Vm, "Status", 1000); }
                    catch (...) {} // A hung worker may only have an earlier authenticated generation.
                    TerminateWorkerHcs(Store, Vm, Grace);
                }
                else if (!ObserveForcedTermination(Vm, Grace))
                    throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT);
                auto After = ::GetTickCount64();
                auto Wait = ::WaitForSingleObject(Vm.Process.get(), After < Grace ? static_cast<DWORD>(Grace - After) : 0);
                if (Wait == WAIT_FAILED) winrt::throw_last_error();
                if (Wait == WAIT_TIMEOUT)
                {
                    if (!Vm.HcsTerminationConfirmed)
                        throw winrt::hresult_error(E_PENDING, L"Native HCS termination could not be confirmed.");
                    // Use the existing process handle, which remains pinned to
                    // this worker even if Windows reuses its PID after exit.
                    if (!::TerminateProcess(Vm.Process.get(), 0))
                    {
                        auto Error = ::GetLastError();
                        if (::WaitForSingleObject(Vm.Process.get(), 0) != WAIT_OBJECT_0)
                            winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                    }
                    Wait = ::WaitForSingleObject(Vm.Process.get(), 5000);
                    if (Wait == WAIT_FAILED) winrt::throw_last_error();
                }
                if (Wait != WAIT_OBJECT_0) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                    L"The worker did not exit after native HCS termination.");
                return ConfirmForcedWorkerExit(Store, Vm);
            }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                auto Message = "Forced stop is unconfirmed (HRESULT " +
                    std::to_string(static_cast<std::uint32_t>(Error.code())) + "): " + winrt::to_string(Error.message());
                if (ControlFailure) *ControlFailure = ControlFailure->empty() ? Message : *ControlFailure + " " + Message;
                Store.Patch(Vm.Profile.at("Id").get<std::string>(), [&](Json& Entry) { Entry["LastError"] = Message; });
                return false;
            }
        }
        return false;
    }
#include "RuntimeServiceRefresh.inl"

    DWORD WINAPI Handler(DWORD ControlCode, DWORD, void*, void* Data)
    {
        auto& State = *static_cast<Context*>(Data);
        if (ControlCode == SERVICE_CONTROL_STOP || ControlCode == SERVICE_CONTROL_SHUTDOWN || ControlCode == SERVICE_CONTROL_PRESHUTDOWN)
        { State.StopReason.store(ControlCode); State.Report(SERVICE_STOP_PENDING); ::SetEvent(State.Stopping.get()); }
        else if (ControlCode == WakeControl) ::SetEvent(State.Changed.get());
        else if (ControlCode != SERVICE_CONTROL_INTERROGATE) return ERROR_CALL_NOT_IMPLEMENTED;
        return NO_ERROR;
    }
    void UnregisterStoppedProfile(Catalog const& store,Json const& profile,std::uint64_t sequence)
    {
        RequireNoPersistedDelegatedColdStart(profile);
        auto id=profile.at("Id").get<std::string>();(void)NanaBox::CanonicalNativeCheckpointId(id);
        auto snapshot=store.Root/(std::wstring(winrt::to_hstring(id))+L".7b");
        if(::_wcsicmp(snapshot.c_str(),winrt::to_hstring(profile.at("SnapshotPath").get<std::string>()).c_str()))
            throw winrt::hresult_access_denied();
        auto guard=RequireProtectedStorage(snapshot);
        auto configuration=NanaBox::DeserializeConfiguration(NanaBox::RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(configuration.Name!=profile.at("Name").get<std::string>())throw winrt::hresult_access_denied();
        std::unique_ptr<NanaBox::HcsStoppedOwnership> owner;
        std::vector<std::unique_ptr<NanaBox::HcsStoppedOwnership>> utilityOwners;
        if(configuration.WcowUtilityVm.Configured)
        {
            if(profile.value("RuntimeRole",std::string())!="WcowUtilityVm"||
                profile.at("WcowConfiguration")!=configuration.WcowUtilityVm.Describe())throw winrt::hresult_access_denied();
            NanaBox::HcsLayers::Store layers;
            for(auto const& entry:Fs::directory_iterator(layers.RootPath()))
            {
                if(entry.path().filename().wstring().rfind(L"wcow-create."+std::wstring(winrt::to_hstring(id))+L".",0)!=0||entry.path().extension()!=L".json")continue;
                auto record=Json::parse(NanaBox::RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
                if(record.at("Phase")!="Published")throw winrt::hresult_error(E_PENDING,L"An uncertain utility-VM creation retains this registration.");
                auto const& parent=record.at("Parent");
                if(parent.at("ManagedId")!=id||parent.at("OwnerSid")!=profile.at("WcowOwnerSid")||
                    parent.at("NamespaceId")!=configuration.HcsIdentity.NamespaceId)throw winrt::hresult_access_denied();
                auto actual=NanaBox::HcsNamespaceIdentity{configuration.HcsIdentity.NamespaceId,parent.at("KernelId").get<std::string>()};
                utilityOwners.push_back(std::make_unique<NanaBox::HcsStoppedOwnership>(actual,configuration.Name));
            }
        }
        else owner=std::make_unique<NanaBox::HcsStoppedOwnership>(configuration);
        NanaBox::CheckpointArtifactStore::Guard publication;
        store.Edit([&](Json& data)
        {
            auto& machines=data.at("Machines");
            for(auto entry=machines.begin();entry!=machines.end();++entry)if(entry->at("Id")==id)
            {
                RequireNoPersistedDelegatedColdStart(*entry);
                if(entry->value("RequestSequence",0ULL)!=sequence||entry->value("PendingAction",std::string())!="Unregister"||
                    entry->value("Phase",std::string())!="Stopped"||entry->value("ProcessId",0UL))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The registered VM changed or is still owned by a runtime.");
                // Keep snapshots, source configurations, checkpoint references
                // and disks. Removing the protected entry also withdraws its
                // file-access approval from subsequent broker authorization.
                machines.erase(entry);return;
            }
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        },false);
    }
    void Supervise(Context& State)
    {
        std::map<std::string, Worker> Workers;
        std::map<std::string, ULONGLONG> Delayed;
        std::map<std::string, Json> Reconnecting;
        auto QuarantineColdLaunch = [&](std::string const& id, Json const& profile)
        {
            if (PersistedDelegatedColdStart(profile)) return;
            try
            {
                auto evidence = ReadColdLaunchRecord(profile);
                if (NanaBox::ManagedColdStartRecovery::DefinitelyNotSpawned(evidence.Phase))
                {
                    bool cleared = false;
                    State.Store.Patch(id, [&](Json& row)
                    {
                        if (row.at("Phase") == "Starting" && row.at("ProcessId") == 0 &&
                            row.at("RequestSequence") == evidence.Sequence && row.at("PendingAction") == "DelegatedStart" &&
                            NanaBox::ManagedColdStartRecovery::SameUnspawnedEvidence(evidence, ReadColdLaunchRecord(row)))
                        {
                            ClearKnownUnspawnedColdLaunch(row);
                            cleared = true;
                        }
                    });
                    if (cleared) return;
                }
            }
            catch (...) {} // malformed or ambiguous evidence is not absence
            Reconnecting.insert_or_assign(id, profile);
            State.Store.Patch(id, [&](Json& row)
            {
                if (row.contains("DelegatedLaunch") && row.at("DelegatedLaunch") == profile.at("DelegatedLaunch") &&
                    row.at("RequestSequence") == profile.at("RequestSequence"))
                    row["Phase"] = "Reconnecting";
            });
        };
        auto Initial = State.Store.Edit([](Json&) {});
        for (auto const& Vm : Initial["Machines"])
        {
            auto Id = Vm.at("Id").get<std::string>();
            if (PersistedDelegatedColdStart(Vm)) continue;
            Worker Existing;
            if (Adopt(State.Store, Vm, Existing))
            {
                auto Pid = Existing.Profile.at("ProcessId");
                Workers.emplace(Id, std::move(Existing));
                State.Store.Patch(Id, [&](Json& Entry) { Entry["ProcessId"] = Pid; Entry["Phase"] = "Reconnecting"; });
                continue;
            }
            if (Vm.contains("ForcedStopTarget") || PossibleOwnedWorker(Vm))
            {
                Reconnecting[Id] = Vm;
                State.Store.Patch(Id, [](Json& Entry) { Entry["Phase"] = "Reconnecting"; });
                continue;
            }
            auto Start = Vm.at("Policy").value("StartAction", "Nothing");
            if (Start == "Start" || (Start == "StartIfRunning" && Vm.value("WasRunning", false)))
                Delayed[Vm.at("Id").get<std::string>()] = ::GetTickCount64() + Vm.at("Policy").value("StartDelaySeconds", 0u) * 1000ULL;
        }
        auto RecoverOwners = [&](bool ApplyStartupPolicy)
        {
            for (auto Pending = Reconnecting.begin(); Pending != Reconnecting.end();)
            {
                auto const& Id = Pending->first;
                auto const& Profile = Pending->second;
                if (PersistedDelegatedColdStart(Profile))
                {
                    Pending = Reconnecting.erase(Pending); // in-memory only
                    continue;
                }
                Worker Existing;
                if (Profile.contains("DelegatedLaunch"))
                {
                    // Observe only. Do not apply default startup or force-stop
                    // policy to a worker whose launch receipt is uncertain.
                    if (ApplyStartupPolicy && Adopt(State.Store, Profile, Existing))
                    {
                        auto evidence = ReadColdLaunchRecord(Profile);
                        bool retired = false;
                        State.Store.Patch(Id, [&](Json& row)
                        {
                            if (!row.contains("DelegatedLaunch") || row.at("RequestSequence") != evidence.Sequence ||
                                !NanaBox::ManagedColdStartRecovery::SameOperation(evidence, ReadColdLaunchRecord(row)))
                                return;
                            row["ProcessId"] = Existing.Profile.at("ProcessId");
                            row["CreationTime"] = Existing.Profile.at("CreationTime");
                            row["ImagePath"] = Existing.Profile.at("ImagePath");
                            row["Phase"] = "Reconnecting";
                            row["LastError"] = "";
                            row.erase("DelegatedLaunch");
                            row.erase("DelegatedStart");
                            if (row.at("PendingAction") == "DelegatedStart") row["PendingAction"] = "";
                            retired = true;
                        });
                        if (retired)
                        {
                            Workers.emplace(Id, std::move(Existing));
                            Pending = Reconnecting.erase(Pending);
                            continue;
                        }
                    }
                    ++Pending;
                    continue;
                }
                if (Adopt(State.Store, Profile, Existing))
                {
                    Workers.emplace(Id, std::move(Existing));
                    Pending = Reconnecting.erase(Pending);
                }
                else if (!PossibleOwnedWorker(Profile))
                {
                    if (!ConfirmForcedStop(State.Store, Profile))
                    {
                        ++Pending;
                        continue;
                    }
                    auto Start = Profile.at("Policy").value("StartAction", "Nothing");
                    if (ApplyStartupPolicy && (Start == "Start" || (Start == "StartIfRunning" && Profile.value("WasRunning", false))))
                        Delayed[Id] = ::GetTickCount64() + Profile.at("Policy").value("StartDelaySeconds", 0u) * 1000ULL;
                    Pending = Reconnecting.erase(Pending);
                }
                else ++Pending;
            }
        };
        State.Report(SERVICE_RUNNING);
        for (;;)
        {
            if (::WaitForSingleObject(State.Stopping.get(), 0) == WAIT_OBJECT_0)
            {
                State.Report(SERVICE_STOP_PENDING);
                auto Latest = State.Store.Edit([](Json&) {});
                const auto Blocked = [&](std::string const& Id)
                {
                    return std::any_of(Latest["Machines"].begin(), Latest["Machines"].end(), [&](Json const& row)
                    { return row.at("Id") == Id && PersistedDelegatedColdStart(row); });
                };
                for (auto& [Id, Vm] : Workers)
                    for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id && !Blocked(Id)) Vm.Profile["Policy"] = Entry.at("Policy");
                for (auto& [Id, Profile] : Reconnecting)
                    for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id) Profile = Entry;
                ULONGLONG Budget = 1000;
                for (auto const& Entry : Latest["Machines"])
                    Budget = (std::max)(Budget, Entry.at("Policy").at("StopTimeoutSeconds").get<ULONGLONG>() * 1000);
                auto Deadline = ::GetTickCount64() + Budget;
                struct StopAttempt
                {
                    std::future<bool> Result;
                    ULONGLONG Deadline = 0;
                    bool Succeeded = false;
                };
                std::map<std::string, StopAttempt> Stops;
                auto ScheduleStops = [&](bool RetryFailed = false)
                {
                    RecoverOwners(false);
                    for (auto& [Id, Attempt] : Stops)
                        if (Attempt.Result.valid() && Attempt.Result.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                        {
                            try { Attempt.Succeeded = Attempt.Result.get(); }
                            catch (...) { Attempt.Succeeded = false; }
                        }
                    for (auto& [Id, Vm] : Workers)
                    {
                        if (Blocked(Id)) continue;
                        auto Found = Stops.find(Id);
                        if (Found != Stops.end())
                        {
                            auto const& Attempt = Found->second;
                            // Retry only a consumed failure in a fresh stop budget.
                            // In-flight and successful owners never get duplicate requests.
                            if (!RetryFailed || Attempt.Result.valid() || Attempt.Succeeded ||
                                ::GetTickCount64() < Attempt.Deadline || Deadline <= Attempt.Deadline) continue;
                        }
                        if (Found == Stops.end())
                            State.Store.Patch(Id, [&](Json& Data) { if (!PersistedDelegatedColdStart(Data)) Data["WasRunning"] = Alive(Vm); });
                        auto Result = std::async(std::launch::async, [&Store = State.Store, &Vm, Deadline]()
                        { return Stop(Store, Vm, Deadline); });
                        Stops.insert_or_assign(Id, StopAttempt{std::move(Result), Deadline, false});
                    }
                };
                for (;;)
                {
                    ScheduleStops();
                    bool Done = std::all_of(Stops.begin(), Stops.end(), [](auto& Entry)
                    { return !Entry.second.Result.valid(); });
                    if (Done && (Reconnecting.empty() || ::GetTickCount64() >= Deadline)) break;
                    State.Report(SERVICE_STOP_PENDING); ::Sleep(1000);
                }
                bool Stopped = Reconnecting.empty();
                for (auto const& [Id, Attempt] : Stops) Stopped = Attempt.Succeeded && Stopped;
                for (auto const& [Id, Attempt] : Stops) if (Attempt.Succeeded) State.Store.Patch(Id, [](Json& Entry)
                { if (!PersistedDelegatedColdStart(Entry)) { Entry["ProcessId"] = 0; Entry["Phase"] = "Stopped"; } });
                if (Stopped) return;
                // A failed ordinary stop must not drop the HCS owners. The OS
                // owns the final preshutdown deadline; keep reporting pending.
                for (auto const& [Id, Vm] : Workers) if (!Blocked(Id) && Alive(Vm)) State.Store.Patch(Id, [](Json& Entry)
                {
                    if (!PersistedDelegatedColdStart(Entry) && Entry.value("LastError", std::string()).empty())
                        Entry["LastError"] = "The configured stop action did not complete; the runtime was retained.";
                });
                if (State.StopReason.load() != SERVICE_CONTROL_STOP)
                {
                    for (;;)
                    {
                        // A pipe may become available after the initial stop budget.
                        // Continue adopting it so late recovery still receives the stop.
                        if (::GetTickCount64() >= Deadline) Deadline = ::GetTickCount64() + Budget;
                        ScheduleStops(true);
                        bool Any = !Reconnecting.empty() || std::any_of(Stops.begin(), Stops.end(), [](auto const& Entry)
                        { return Entry.second.Result.valid() || !Entry.second.Succeeded; });
                        if (!Any) return;
                        State.Report(SERVICE_STOP_PENDING); ::Sleep(1000);
                    }
                }
                for (auto const& [Id, Profile] : Reconnecting) State.Store.Patch(Id, [](Json& Entry)
                { if (!PersistedDelegatedColdStart(Entry)) { Entry["PendingAction"] = "Stop"; Entry["RequestSequence"] = Entry.value("RequestSequence", 0ULL) + 1; } });
                ::ResetEvent(State.Stopping.get()); State.Report(SERVICE_RUNNING);
            }
            auto Data = State.Store.Edit([](Json&) {});
            for (auto const& Profile : Data["Machines"])
            {
                auto Id = Profile.at("Id").get<std::string>();
                if (PersistedDelegatedColdStart(Profile))
                {
                    Delayed.erase(Id);
                    Reconnecting.erase(Id);
                    continue; // preserve durable evidence; no fallback action
                }
                auto Found = Workers.find(Id);
                if (auto Pending = Reconnecting.find(Id); Pending != Reconnecting.end())
                {
                    Pending->second = Profile;
                    RecoverOwners(true);
                    Found = Workers.find(Id);
                    if (Reconnecting.find(Id) != Reconnecting.end()) continue;
                }
                // A persisted delegated receipt without an in-memory owner
                // cannot fall through to the generic delayed Start branch.
                if (Found == Workers.end() && Profile.contains("DelegatedLaunch"))
                {
                    Delayed.erase(Id);
                    QuarantineColdLaunch(Id, Profile);
                    continue;
                }
                if (Found != Workers.end() && !Alive(Found->second))
                {
                    if (!ConfirmForcedWorkerExit(State.Store, Found->second)) continue;
                    DWORD Exit = 0; auto ExitKnown = ::GetExitCodeProcess(Found->second.Process.get(), &Exit);
                    auto Failure = ExitKnown && Exit != 0 ? WorkerFailure(Found->second, Exit) : std::string();
                    State.Store.Patch(Id, [&](Json& Vm)
                    {
                        Vm["ProcessId"] = 0; Vm["Phase"] = "Stopped"; Vm["ExitCode"] = Exit; Vm["WasRunning"] = false;
                        // Only use this launch's marked failure with its verified exit code.
                        // Keep a more specific control error if one was already recorded.
                        if (ExitKnown && Exit != 0 && Vm.value("LastError", std::string()).empty())
                        {
                            char Message[128]{};
                            ::sprintf_s(Message, "The virtual machine runtime exited with code 0x%08lX. Inspect its worker log for details.", Exit);
                            Vm["LastError"] = Failure.empty() ? std::string(Message) : Failure;
                        }
                    });
                    Workers.erase(Found); Found = Workers.end();
                }
                if (Found != Workers.end()) Found->second.Profile["Policy"] = Profile.at("Policy");
                if (Found != Workers.end() && !Found->second.Profile.contains("ForcedStopTarget") &&
                    !Found->second.ReadyReported && ::WaitForSingleObject(Found->second.Ready.get(), 0) == WAIT_OBJECT_0)
                {
                    // Readiness alone does not identify the HCS instance. Publish the
                    // runtime identity only after a reply from the pinned worker.
                    try
                    {
                        auto Status = Control(Found->second, "Status", 1000);
                        if (Status.at("ProcessId") != Found->second.Profile.at("ProcessId"))
                            throw winrt::hresult_access_denied();
                        auto RuntimeId = Status.at("RuntimeId");
                        State.Store.Patch(Id, [&](Json& Vm)
                        { Vm["Phase"] = "Running"; Vm["WasRunning"] = true; Vm["RuntimeId"] = RuntimeId; });
                        Found->second.LastOwnerStatus = std::move(Status);
                        Found->second.ReadyReported = true;
                    }
                    catch (...) {} // A busy owner must be retried, never replaced.
                }
                auto Action = Profile.value("PendingAction", "");
                auto Sequence = Profile.value("RequestSequence", 0ULL);
                bool Current = false;
                State.Store.Edit([&](Json& Latest) { for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id)
                    Current = Entry.value("RequestSequence", 0ULL) == Sequence; });
                if (!Current) continue;
                if(Action=="Unregister")
                {
                    // The supervisor owns delayed startup and worker adoption;
                    // serialize removal here instead of erasing a profile from
                    // a controller thread while an old startup copy is in use.
                    Delayed.erase(Id);
                    try
                    {
                        if(Found!=Workers.end()&&Alive(Found->second))
                            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Stop the virtual machine before unregistering it.");
                        UnregisterStoppedProfile(State.Store,Profile,Sequence);
                        Workers.erase(Id);Reconnecting.erase(Id);
                    }
                    catch(...)
                    {
                        auto error=winrt::to_string(Mile::WinRT::ToHResultError().message());
                        State.Store.Patch(Id,[&](Json& entry)
                        {if(entry.value("RequestSequence",0ULL)==Sequence){entry["LastError"]=error;entry["PendingAction"]="";}});
                    }
                    continue;
                }
                if (Action == "DelegatedStart")
                {
                    Delayed.erase(Id);
                    if (Found != Workers.end()) continue; // only that worker can consume the ticket
                    std::optional<NanaBox::DelegatedColdStart::StoragePin> storePin, markerPin;
                    bool catalogTrusted = false;
                    ColdLaunchWitness launch;
                    launch.Sequence = Sequence;
                    try
                    {
                        storePin.emplace(State.Store.Root, true);
                        markerPin.emplace(State.Store.Root / L"service.json", false);
                        ValidateColdStartCatalog(State.Store);
                        catalogTrusted = true;
                        State.Store.Edit([&](Json& latest)
                        {
                            // A no-op transaction retains the catalog lock for
                            // the immediate, existing protected launcher below.
                            auto& row = ColdStartFindRegistration(latest, Id);
                            if (row.at("PendingAction") != "DelegatedStart" || row.at("RequestSequence") != Sequence)
                                throw winrt::hresult_access_denied();
                        }, false, 1000, [&]()
                        {
                            NanaBox::RequireDelegatedColdStartHostInputsVerified();
                            auto latest = State.Store.Edit([](Json&) {}, false, 1000);
                            auto const& row = ColdStartFindRegistration(latest, Id);
                            auto const& reservation = row.at("DelegatedStart");
                            NanaBox::ManagedColdStartReservation::Validate(reservation);
                            using namespace NanaBox::ManagedPowerDelegation;
                            auto time = ColdStartUnix();
                            if (row.at("Phase") != "Stopped" || Number(row.at("ProcessId")) ||
                                reservation.at("Dispatched").get<bool>() ||
                                reservation.at("Sequence") != Sequence || time >= Number(reservation.at("ExpiresUnix")) ||
                                GetTickCount64() >= Number(reservation.at("SubmitBeforeTick")) ||
                                reservation.at("ServicePid") != ::GetCurrentProcessId() ||
                                reservation.at("ServiceCreation") != NanaBox::RuntimeControlDetail::CreationTime(::GetCurrentProcess()) ||
                                ColdStartService(State.Store).dwProcessId != ::GetCurrentProcessId())
                                throw winrt::hresult_access_denied();
                            auto path = ColdStartPath(State.Store, row, Id);
                            NanaBox::DelegatedColdStart::StoragePin pin(path, false);
                            auto bytes = NanaBox::RuntimeStorage::ReadProtectedText(path, 16 * 1024 * 1024);
                            auto config = NanaBox::DeserializeConfiguration(bytes);
                            auto digest = ColdStartDigest(bytes);
                            if (config.WcowUtilityVm.Configured || !config.SaveStateFile.empty() ||
                                reservation.at("SnapshotDigest") != digest)
                                throw winrt::hresult_access_denied();
                            auto admission = row;
                            admission["PendingAction"] = "";
                            auto observed = NanaBox::ManagedColdStartReservation::Snapshot(row, digest, Sequence);
                            Json request{{"Version", 1}, {"VmId", Id}, {"Verb", "Start"}, {"RuntimeId", ""},
                                {"Generation", 0}, {"ExpectedSequence", Sequence}, {"GrantRevision", reservation.at("GrantRevision")}};
                            if (!Permits(request, admission, observed, reservation.at("Sid").get<std::string>(), ColdStartUnix()))
                                throw winrt::hresult_access_denied();
                            { NanaBox::HcsStoppedOwnership proof(config); } // the worker takes its own continuous proof
                            auto image = Fs::path(::GetCurrentProcessModulePath());
                            NanaBox::DelegatedColdStart::StoragePin imagePin(image, false);
                            NanaBox::DelegatedColdStart::StoragePin inputDir(Fs::path(
                                winrt::to_hstring(row.at("WorkingDirectory").get<std::string>()).c_str()), true);
                            // Mark the attempt durably before spawn. A worker exit
                            // before ticket consumption never triggers re-launch.
                            State.Store.Patch(Id, [&](Json& fresh)
                            { fresh.at("DelegatedStart")["Dispatched"] = true; });
                            launch.Ticket = reservation.at("Id").get<std::string>();
                            auto vm = Launch(State.Store, row, &launch);
                            auto workerProfile = vm.Profile;
                            Workers.emplace(Id, std::move(vm));
                            State.Store.Patch(Id, [&](Json& fresh)
                            {
                                fresh["ProcessId"] = workerProfile.at("ProcessId");
                                fresh["CreationTime"] = workerProfile.at("CreationTime");
                                fresh["ImagePath"] = workerProfile.at("ImagePath");
                                fresh["LastError"] = "";
                            });
                        });
                    }
                    catch (...)
                    {
                        Json reconnect;
                        if (catalogTrusted) State.Store.Patch(Id, [&](Json& row)
                        {
                            if (row.at("RequestSequence") != Sequence || row.at("PendingAction") != "DelegatedStart")
                                return;
                            if (!row.contains("DelegatedLaunch"))
                            {
                                // Failure before the existing launcher sealed
                                // any attempt (including any admission refusal).
                                if (row.at("Phase") == "Stopped" && row.at("ProcessId") == 0 &&
                                    NanaBox::ManagedColdStartRecovery::DefinitelyNotSpawned(launch.Phase))
                                    ClearKnownUnspawnedColdLaunch(row);
                                return;
                            }
                            auto current = ReadColdLaunchRecord(row);
                            auto outcome = NanaBox::ManagedColdStartRecovery::ResolveFailure(launch, current);
                            if (outcome == ColdLaunchResolution::Stopped && row.at("ProcessId") == 0)
                            {
                                ClearKnownUnspawnedColdLaunch(row);
                                return;
                            }
                            if (outcome != ColdLaunchResolution::Reconnecting) return;
                            row["DelegatedLaunch"] = ColdLaunchRecord(launch);
                            row.erase("DelegatedStart");
                            row["PendingAction"] = "";
                            row["Phase"] = "Reconnecting";
                            row["LastError"] = "Delegated cold-start worker submission is unconfirmed. Inspect before any retry.";
                            reconnect = row;
                        });
                        if (!reconnect.is_null())
                        {
                            Workers.erase(Id);
                            Reconnecting.insert_or_assign(Id, std::move(reconnect));
                        }
                    }
                    continue;
                }
                if (Action == "Start") Delayed[Id] = ::GetTickCount64();
                if (Action == "Stop")
                {
                    Delayed.erase(Id);
                    State.Store.Patch(Id, [](Json& Vm) { Vm["WasRunning"] = false; });
                    std::string ControlFailure;
                    if (Found != Workers.end() && !Stop(State.Store, Found->second, 0, &ControlFailure))
                        State.Store.Patch(Id, [&](Json& Vm)
                        {
                            if (!ControlFailure.empty()) Vm["LastError"] = ControlFailure;
                            else if (Vm.value("LastError", std::string()).empty())
                                Vm["LastError"] = "The virtual machine did not stop within its configured timeout.";
                        });
                }
                auto Scheduled = Delayed.find(Id);
                if (Scheduled != Delayed.end() && Scheduled->second <= ::GetTickCount64())
                {
                    try
                    {
                        if (Found == Workers.end())
                        {
                            if (OwnedByAnotherFrontend(Profile)) throw winrt::hresult_error(HCS_E_SYSTEM_ALREADY_EXISTS);
                            auto Vm = Launch(State.Store, Profile);
                            auto Pid = Vm.Profile.at("ProcessId"); auto Ready = Vm.Profile.at("ReadyEvent"); auto Image = Vm.Profile.at("ImagePath");
                            auto Created = Vm.Profile.at("CreationTime");
                            Workers.emplace(Id, std::move(Vm));
                            State.Store.Patch(Id, [&](Json& Entry) { Entry["ProcessId"] = Pid; Entry["CreationTime"] = Created; Entry["ReadyEvent"] = Ready; Entry["ImagePath"] = Image; Entry["Phase"] = "Starting"; Entry["LastError"] = ""; });
                        }
                    }
                    catch (...) { auto Error = winrt::to_string(Mile::WinRT::ToHResultError().message()); State.Store.Patch(Id, [&](Json& Entry) { Entry["LastError"] = Error; Entry["Phase"] = "Stopped"; }); }
                    Delayed.erase(Scheduled);
                }
                if (!Action.empty()) State.Store.Patch(Id, [&](Json& Vm)
                { if (Vm.value("RequestSequence", 0ULL) == Sequence) Vm["PendingAction"] = ""; });
            }
            HANDLE Events[]{State.Stopping.get(), State.Changed.get()};
            ::WaitForMultipleObjects(2, Events, FALSE, 1000);
        }
    }
    void WINAPI ServiceMain(DWORD, LPWSTR*)
    {
        auto& State = *Active;
        State.Handle = ::RegisterServiceCtrlHandlerExW(State.Store.Name.c_str(), Handler, &State);
        if (!State.Handle) return;
        State.Report(SERVICE_START_PENDING);
        try
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
            State.Store.Check();
            std::unique_ptr<NanaBox::GuestFilesystemInventoryRpc::Server> Inventory;
            HRESULT InventoryError=S_OK;
            try{Inventory=std::make_unique<NanaBox::GuestFilesystemInventoryRpc::Server>(State.Store.Root.wstring(),State.Store.Name);}
            catch(...){InventoryError=Mile::WinRT::ToHResultError().code();}
            std::unique_ptr<NanaBox::GuestFilesystemMaintenanceRpc::Server> Maintenance;
            HRESULT MaintenanceError=E_NOTIMPL;
            if(State.Store.Name==L"NanaBox.Runtime"&&!::_wcsicmp(State.Store.Root.wstring().c_str(),DefaultRoot().c_str()))
            {
                try
                {Maintenance=std::make_unique<NanaBox::GuestFilesystemMaintenanceRpc::Server>([](){NanaBox::EnsureGuestFilesystemHostRegistration(true);});MaintenanceError=S_OK;}
                catch(...){MaintenanceError=Mile::WinRT::ToHResultError().code();}
            }
            // Discovery failure must not prevent VM startup/shutdown management.
            // A squatted endpoint is not permission to replace another listener.
            State.Store.Edit([&](Json& Data)
            {FILETIME created{},exited{},kernel{},user{};
                winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exited,&kernel,&user));
                Data["ServiceCapabilities"]={{"Version",1},{"ProcessId",::GetCurrentProcessId()},
                    {"CreationTime",(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime},
                    {"QueuedUnregisterV1",true},{"RuntimeBuildIdentity",NanaBox::RuntimeBuild::Current()}};
                Data["GuestFilesystemDiscovery"]={{"Available",bool(Inventory)}, {"HResult",static_cast<std::uint32_t>(InventoryError)}};
                Data["GuestFilesystemMaintenance"]={{"Available",bool(Maintenance)},{"HResult",static_cast<std::uint32_t>(MaintenanceError)}};});
            std::unique_ptr<NanaBox::HostNatDhcp::Lifecycle> Dhcp;
            if (State.Store.Name == L"NanaBox.Runtime" && !::_wcsicmp(State.Store.Root.c_str(), DefaultRoot().c_str()))
            {
                CreateProtectedDirectory(State.Store.Root / L"Dhcp");
                Dhcp = std::make_unique<NanaBox::HostNatDhcp::Lifecycle>(State.Store.Root, State.Stopping.get());
            }
            Supervise(State);Dhcp.reset();Maintenance.reset();Inventory.reset();State.Report(SERVICE_STOPPED);
        }
        catch (...) { State.Report(SERVICE_STOPPED, static_cast<DWORD>(Mile::WinRT::ToHResultError().code())); }
    }
}

int NanaBox::RunRuntimeService(std::wstring const& Root, std::wstring const& Name) noexcept
{
    try
    {
        Context State(Root, Name); Active = &State;
        auto Reset = Mile::ScopeExitTaskHandler([]() { Active = nullptr; });
        SERVICE_TABLE_ENTRYW Table[]{{const_cast<LPWSTR>(Name.c_str()), ServiceMain}, {nullptr, nullptr}};
        winrt::check_bool(::StartServiceCtrlDispatcherW(Table)); return 0;
    }
    catch (...) { return static_cast<int>(Mile::WinRT::ToHResultError().code()); }
}

nlohmann::json NanaBox::ReadRuntimeGuestFilesystemState(std::wstring const& Root,
    std::wstring const& Name, std::string const& ManagedId, HANDLE CallerToken,
    std::function<void(char const*)> const& Trace)
{
    auto Stage=[&](char const* Value){if(Trace)Trace(Value);};
    Stage("runtime authorization caller");
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    if ((ManagedId.size() != 36 && ManagedId.size() != 38) || winrt::guid(ManagedId) == winrt::guid{})
        throw winrt::hresult_invalid_argument(L"Invalid managed virtual machine identifier.");
    TOKEN_TYPE Type{}; TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenType, &Type, sizeof(Type), &Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenElevation, &Elevation, sizeof(Elevation), &Bytes));
    if (Type != TokenPrimary || Elevation.TokenIsElevated) throw winrt::hresult_access_denied();
    ::GetTokenInformation(CallerToken, TokenUser, nullptr, 0, &Bytes);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(TOKEN_USER) || Bytes > 65536)
        throw winrt::hresult_access_denied();
    std::vector<BYTE> User(Bytes);
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenUser, User.data(), Bytes, &Bytes));
    LPWSTR SidText = nullptr;
    winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid, &SidText));
    auto FreeSid = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(SidText); });
    auto Sid = winrt::to_string(SidText);
    if (!IsGuestFilesystemAccountSid(Sid)) throw winrt::hresult_access_denied();

    Stage("runtime service ownership");
    Catalog Store(Root, Name);
    auto Service = OpenService(Store, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    auto RequireService = [&]()
    {
        SERVICE_STATUS Status{}; winrt::check_bool(::QueryServiceStatus(Service.get(), &Status));
        if (Status.dwCurrentState != SERVICE_RUNNING) throw winrt::hresult_access_denied(L"The runtime service is not running.");
    };
    RequireService();
    auto DirectoryGuard = Store.Check();
    auto ReadEntry = [&]()
    {
        Json Selected; unsigned Count = 0;
        Store.Edit([&](Json& Data)
        {
            for (auto const& Entry : Data.at("Machines"))
                if (winrt::guid(Entry.at("Id").get<std::string>()) == winrt::guid(ManagedId)) { Selected = Entry; ++Count; }
            if(Count==1)
            {
                auto Access=RequireApprovedGuestFilesystemAccess(Selected.at("GuestFilesystemApproval"),Sid);
                ValidateGuestFilesystemAliasReservation(Data.at("Machines"),Selected.at("Id").get<std::string>(),Access);
            }
        }, false, 1000);
        if (Count != 1) throw winrt::hresult_access_denied(L"The managed virtual machine identity is ambiguous or missing.");
        return Selected;
    };
    Stage("runtime approved policy");
    auto Entry = ReadEntry();
    auto Approval = Entry.at("GuestFilesystemApproval");
    (void)RequireApprovedGuestFilesystemAccess(Approval, Sid);
    Stage("runtime approved snapshot");
    auto Snapshot = Store.Root / (winrt::to_hstring(Entry.at("Id").get<std::string>()).c_str() + std::wstring(L".7b"));
    if (Entry.at("SnapshotPath").get<std::string>() != winrt::to_string(Snapshot.wstring()))
        throw winrt::hresult_access_denied(L"The approved configuration is outside this service.");
    auto SnapshotGuard = RequireProtectedStorage(Snapshot);
    auto Configuration = DeserializeConfiguration(RuntimeStorage::ReadProtectedText(Snapshot, 16 * 1024 * 1024));
    if (Entry.at("Name") != Configuration.Name) throw winrt::hresult_access_denied(L"The approved configuration identity changed.");
    Stage("runtime owner adoption");
    Worker Vm;
    if (!Adopt(Store, Entry, Vm, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) || !Alive(Vm)) throw winrt::hresult_access_denied(L"The managed runtime is unavailable.");
    Stage("runtime owner image");
    auto Image = Fs::path(winrt::to_hstring(Vm.Profile.at("ImagePath").get<std::string>()).c_str());
    auto HostId = Image.parent_path().filename().wstring();
    if (HostId.size() <= 5 || winrt::guid(std::wstring_view(HostId).substr(5)) == winrt::guid{})
        throw winrt::hresult_access_denied(L"The runtime host identity is invalid.");
    auto HostGuard = RequireProtectedStorage(Image.parent_path());
    auto ImageGuard = RequireProtectedStorage(Image);
    FILETIME Created{}, Exited{}, Kernel{}, UserTime{};
    winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &UserTime));
    RuntimeControlOwner Owner{::GetProcessId(Vm.Process.get()),
        (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime};
    Stage("runtime live status");
    auto Status = Control(Vm, "Status", 1000);
    RequireRuntimeHcsIdentity(Configuration,Status);
    Stage("runtime instance binding");
    auto Bound = BindGuestFilesystemRuntime(Approval, Status, Owner, Sid);
    auto Result = ConfirmGuestFilesystemRuntime(Entry, Bound, Owner, Sid, [&]()
    {
        Stage("runtime final epoch");
        return RequestRuntimeControlFromOwner(Snapshot.wstring(),
            {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", Bound.at("Instance")}}, Owner, 1000);
    }, [&](){Stage("runtime final approval");return ReadEntry();});
    Stage("runtime final owner lifetime");
    if (!Alive(Vm)) throw winrt::hresult_access_denied(L"The approved runtime exited.");
    Stage("runtime final service status");
    RequireService();
    return Result;
}

namespace
{
std::string RuntimeInteractiveUserSid(HANDLE CallerToken)
{
    TOKEN_TYPE Type{};TOKEN_ELEVATION Elevation{};DWORD Bytes=0,Session=0,AppContainer=0;
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenType,&Type,sizeof(Type),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenElevation,&Elevation,sizeof(Elevation),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenSessionId,&Session,sizeof(Session),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenIsAppContainer,&AppContainer,sizeof(AppContainer),&Bytes));
    if(Type!=TokenPrimary||Elevation.TokenIsElevated||!Session||AppContainer||::IsTokenRestricted(CallerToken))
        throw winrt::hresult_access_denied();
    ::GetTokenInformation(CallerToken,TokenUser,nullptr,0,&Bytes);
    if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||Bytes<sizeof(TOKEN_USER)||Bytes>65536)
        throw winrt::hresult_access_denied();
    std::vector<BYTE> User(Bytes);
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenUser,User.data(),Bytes,&Bytes));
    LPWSTR SidText=nullptr;
    winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid,&SidText));
    auto FreeSid=Mile::ScopeExitTaskHandler([&](){::LocalFree(SidText);});
    auto Sid=winrt::to_string(SidText);
    if(!NanaBox::IsGuestFilesystemAccountSid(Sid))throw winrt::hresult_access_denied();
    return Sid;
}
}

namespace
{
    std::uint64_t ColdStartUnix()
    {
        auto value = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (value <= 0) throw winrt::hresult_access_denied();
        return static_cast<std::uint64_t>(value);
    }

    std::string ColdStartDigest(std::string const& bytes)
    {
        if (bytes.empty() || bytes.size() > 16 * 1024 * 1024) throw winrt::hresult_access_denied();
        unsigned char hash[32]{};
        auto status = ::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
            reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()), hash, sizeof(hash));
        if (status < 0) throw winrt::hresult_error(E_FAIL);
        static constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (auto b : hash) { result += hex[b >> 4]; result += hex[b & 15]; }
        return result;
    }

    SERVICE_STATUS_PROCESS ColdStartService(Catalog const& store)
    {
        auto service = OpenService(store, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
        SERVICE_STATUS_PROCESS state{}; DWORD bytes = 0;
        winrt::check_bool(::QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO,
            reinterpret_cast<BYTE*>(&state), sizeof(state), &bytes));
        if (state.dwCurrentState != SERVICE_RUNNING || !state.dwProcessId) throw winrt::hresult_access_denied();
        return state;
    }

    Fs::path ColdStartPath(Catalog const& store, Json const& row, std::string const& id)
    {
        auto path = store.Root / (std::wstring(winrt::to_hstring(id)) + L".7b");
        if (::_wcsicmp(path.c_str(), winrt::to_hstring(row.at("SnapshotPath").get<std::string>()).c_str()))
            throw winrt::hresult_access_denied();
        return path;
    }
}

void NanaBox::RequireDelegatedColdStartHostInputsVerified()
{
    // No runtime flag or persisted grant can substitute for native host-input
    // admission. A later implementation must bind and retain typed VM
    // disks/parents, boot media and state paths, not only the configuration.
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        L"Delegated cold start is unavailable until all configured host inputs can be verified.");
}

nlohmann::json NanaBox::RequestDelegatedColdStart(std::wstring const& Root, std::wstring const& Name,
    HANDLE CallerToken, Json const& Input, bool Inspect, std::function<void()> const& CheckCancellation)
{
    RequireDelegatedColdStartHostInputsVerified();
    using namespace NanaBox::ManagedPowerDelegation;
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    auto sid = RuntimeInteractiveUserSid(CallerToken);
    auto id = CanonicalNativeCheckpointId(Input.at("VmId").get<std::string>());
    DelegatedColdStart::StoragePin storePin(Fs::path(Root), true);
    DelegatedColdStart::StoragePin markerPin(Fs::path(Root) / L"service.json", false);
    Catalog store(Root, Name);
    ValidateColdStartCatalog(store);
    if (ColdStartService(store).dwProcessId != ::GetCurrentProcessId()) throw winrt::hresult_access_denied();
    Json result;
    store.Edit([&](Json& data)
    {
        if (CheckCancellation) CheckCancellation();
        auto& entry = ColdStartFindRegistration(data, id);
        if (entry.contains("RuntimeRole") || entry.contains("DelegatedStart") || entry.contains("ForcedStopTarget") ||
            entry.at("Phase") != "Stopped" || Number(entry.at("ProcessId")) ||
            !entry.at("PendingAction").get<std::string>().empty()) throw winrt::hresult_access_denied();
        auto policy = Policy(entry);
        auto now = ColdStartUnix();
        std::uint64_t expiry = 0;
        for (auto const& grant : policy.at("Grants"))
            if (grant.at("Sid") == sid && grant.at("Start").get<bool>() &&
                Number(grant.at("IssuedUnix")) <= now && now < Number(grant.at("ExpiresUnix")))
                expiry = Number(grant.at("ExpiresUnix"));
        if (!expiry) throw winrt::hresult_access_denied();
        auto path = ColdStartPath(store, entry, id);
        DelegatedColdStart::StoragePin pathPin(path, false);
        DelegatedColdStart::StoragePin workPin(Fs::path(
            winrt::to_hstring(entry.at("WorkingDirectory").get<std::string>()).c_str()), true);
        auto bytes = RuntimeStorage::ReadProtectedText(path, 16 * 1024 * 1024);
        auto digest = ColdStartDigest(bytes);
        auto config = DeserializeConfiguration(bytes);
        if (config.WcowUtilityVm.Configured || config.Name.empty() || !config.SaveStateFile.empty())
            throw winrt::hresult_access_denied();
        HcsStoppedOwnership proof(config);
        auto sequence = Number(entry.at("RequestSequence"));
        if (sequence >= (std::numeric_limits<std::uint64_t>::max)() - 1)
            throw winrt::hresult_access_denied();
        auto observation = ManagedColdStartReservation::Snapshot(entry, digest, sequence);
        Json exact{{"Version", 1}, {"VmId", id}, {"Verb", "Start"}, {"GrantRevision", policy.at("Revision")},
            {"ExpectedSequence", sequence}, {"RuntimeId", ""}, {"Generation", 0}};
        auto desired = Inspect ? exact : Input;
        if (!Inspect)
        {
            if (desired.at("SnapshotDigest") != digest) throw winrt::hresult_access_denied();
            desired.erase("SnapshotDigest");
        }
        if (!Permits(desired, entry, observation, sid, ColdStartUnix())) throw winrt::hresult_access_denied();
        result = exact;
        result["SnapshotDigest"] = digest;
        if (Inspect) return;
        if (CheckCancellation) CheckCancellation();
        if (ColdStartService(store).dwProcessId != ::GetCurrentProcessId() || ColdStartUnix() >= expiry)
            throw winrt::hresult_access_denied();
        auto ticket = HcsNamespaceIdentity::NewKernelId();
        entry["RequestSequence"] = sequence + 1;
        entry["PendingAction"] = "DelegatedStart";
        entry["DelegatedStart"] = {{"Id", ticket}, {"Sid", sid}, {"GrantRevision", policy.at("Revision")},
            {"Sequence", sequence + 1}, {"SnapshotDigest", digest}, {"ExpiresUnix", expiry},
            {"SubmitBeforeTick", ::GetTickCount64() + 15000}, {"ServicePid", ::GetCurrentProcessId()},
            {"ServiceCreation", RuntimeControlDetail::CreationTime(::GetCurrentProcess())}, {"Dispatched", false}};
    }, false, 1000);
    return result;
}

void NanaBox::ConsumeDelegatedColdStart(std::wstring const& SnapshotPath, std::wstring const& Ticket,
    std::wstring const& ReadyEvent, std::string const& ExactConfiguration)
{
    RequireDelegatedColdStartHostInputsVerified();
    auto ticket = CanonicalNativeCheckpointId(winrt::to_string(Ticket));
    auto path = Fs::path(SnapshotPath);
    DelegatedColdStart::StoragePin pathPin(path, false);
    auto id = CanonicalNativeCheckpointId(winrt::to_string(path.stem().wstring()));
    auto root = path.parent_path();
    DelegatedColdStart::StoragePin storePin(root, true);
    DelegatedColdStart::StoragePin markerPin(root / L"service.json", false);
    auto marker = Json::parse(RuntimeStorage::ReadProtectedText(root / L"service.json", 65536));
    Catalog store(root.wstring(), std::wstring(winrt::to_hstring(marker.at("ServiceName").get<std::string>())));
    ValidateColdStartCatalog(store);
    auto state = ColdStartService(store);
    winrt::handle service(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, state.dwProcessId));
    if (!service) throw winrt::hresult_access_denied();
    auto created = RuntimeControlDetail::CreationTime(service.get());
    store.Edit([&](Json& data)
    {
        auto& entry = ColdStartFindRegistration(data, id);
        if (::_wcsicmp(ColdStartPath(store, entry, id).c_str(), path.c_str()) ||
            ::WaitForSingleObject(service.get(), 0) != WAIT_TIMEOUT ||
            ColdStartService(store).dwProcessId != state.dwProcessId)
            throw winrt::hresult_access_denied();
        auto work = Fs::path(winrt::to_hstring(entry.at("WorkingDirectory").get<std::string>()).c_str());
        if (::_wcsicmp(work.c_str(), Fs::current_path().c_str())) throw winrt::hresult_access_denied();
        DelegatedColdStart::StoragePin workPin(work, true);
        if (RuntimeStorage::ReadProtectedText(path, 16 * 1024 * 1024) != ExactConfiguration)
            throw winrt::hresult_access_denied();
        auto launch = ReadColdLaunchRecord(entry);
        ColdLaunchWitness current{ColdLaunchStage::Spawned, ticket, winrt::to_string(ReadyEvent),
            entry.at("RequestSequence").get<std::uint64_t>(), ::GetCurrentProcessId(),
            RuntimeControlDetail::CreationTime(::GetCurrentProcess())};
        if (launch.Phase != ColdLaunchStage::Spawned || !launch.Pid || !launch.Creation ||
            !ManagedColdStartRecovery::MatchesOwner(launch, current))
            throw winrt::hresult_access_denied();
        entry = ManagedColdStartReservation::Consume(entry, entry.at("DelegatedStart"), ticket,
            ColdStartDigest(ExactConfiguration), ColdStartUnix(), ::GetTickCount64(), state.dwProcessId,
            created, ::GetCurrentProcessId(), RuntimeControlDetail::CreationTime(::GetCurrentProcess()));
        entry.erase("DelegatedLaunch");
    }, false, 2000, [&]()
    {
        if (::WaitForSingleObject(service.get(), 0) != WAIT_TIMEOUT ||
            ColdStartService(store).dwProcessId != state.dwProcessId)
            throw winrt::hresult_access_denied();
    });
}
nlohmann::json NanaBox::RequestDelegatedNormalShutdown(std::wstring const& Root,
    std::wstring const& Name, HANDLE CallerToken, Json const& Input, bool Inspect,
    std::function<void()> const& CheckCancellation)
{
    using namespace NanaBox::ManagedPowerDelegation;
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    auto sid = RuntimeInteractiveUserSid(CallerToken);
    auto id = CanonicalNativeCheckpointId(Input.at("VmId").get<std::string>());
    Catalog store(Root, Name);
    auto service = OpenService(store, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    auto running = [&]()
    {
        SERVICE_STATUS_PROCESS state{}; DWORD bytes = 0;
        winrt::check_bool(::QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO,
            reinterpret_cast<BYTE*>(&state), sizeof(state), &bytes));
        if (state.dwCurrentState != SERVICE_RUNNING || state.dwProcessId != ::GetCurrentProcessId())
            throw winrt::hresult_access_denied();
    };
    auto now = []()
    {
        auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (seconds <= 0) throw winrt::hresult_access_denied();
        return static_cast<std::uint64_t>(seconds);
    };
    running();
    // The authenticated worker checks hosted dependencies under its own
    // parent guard. Never retain a cross-process dependency-store lock here.
    Worker worker;
    winrt::handle snapshotGuard, hostGuard, imageGuard;
    RuntimeControlOwner owner{};
    std::uint64_t expires = 0;
    Json committedInput, admittedEntry, observed, instance;
    std::wstring snapshotPath;
    store.Edit([&](Json& data)
    {
        if (CheckCancellation) CheckCancellation();
        running();
        Json* entry = nullptr;
        for (auto& row : data.at("Machines")) if (row.at("Id") == id)
        {
            if (entry) throw winrt::hresult_access_denied();
            entry = &row;
        }
        if (entry) RequireNoPersistedDelegatedColdStart(*entry);
        if (!entry || entry->contains("RuntimeRole") || entry->contains("ForcedStopTarget") ||
            entry->value("PendingAction", std::string()) != "") throw winrt::hresult_access_denied();
        auto policy = Policy(*entry);
        auto time = now();
        for (auto const& grant : policy.at("Grants"))
            if (grant.at("Sid") == sid && grant.at("Stop").get<bool>() &&
                Number(grant.at("IssuedUnix")) <= time && time < Number(grant.at("ExpiresUnix"))) expires = Number(grant.at("ExpiresUnix"));
        if (!expires) throw winrt::hresult_access_denied();
        auto expectedSnapshot = store.Root / (std::wstring(winrt::to_hstring(id)) + L".7b");
        if (::_wcsicmp(expectedSnapshot.c_str(), winrt::to_hstring(entry->at("SnapshotPath").get<std::string>()).c_str()))
            throw winrt::hresult_access_denied();
        snapshotPath = expectedSnapshot.wstring();
        snapshotGuard = RequireProtectedStorage(expectedSnapshot);
        auto config = DeserializeConfiguration(RuntimeStorage::ReadProtectedText(expectedSnapshot, 16 * 1024 * 1024));
        if (!Adopt(store, *entry, worker, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) || !Alive(worker))
            throw winrt::hresult_access_denied();
        auto image = Fs::path(winrt::to_hstring(worker.Profile.at("ImagePath").get<std::string>()).c_str());
        hostGuard = RequireProtectedStorage(image.parent_path());
        imageGuard = RequireProtectedStorage(image);
        owner = {::GetProcessId(worker.Process.get()), RuntimeControlDetail::CreationTime(worker.Process.get())};
        if (entry->at("ProcessId") != owner.ProcessId || entry->at("CreationTime") != owner.ProcessCreationTime)
            throw winrt::hresult_access_denied();
        auto status = Control(worker, "Status", 1000);
        RequireRuntimeHcsIdentity(config, status);
        instance = RuntimeInstanceFromStatus(status);
        auto runtime = CanonicalNativeCheckpointId(instance.at("RuntimeId").get<std::string>());
        auto sequence = entry->value("RequestSequence", std::uint64_t{0});
        observed = {{"VmId", id}, {"Sequence", sequence}, {"Verified", true}, {"State", status.at("State")},
            {"RuntimeId", runtime}, {"Generation", instance.at("Generation")}};
        committedInput = Inspect ? Json{{"Version", 1}, {"VmId", id}, {"Verb", "Stop"},
            {"GrantRevision", policy.at("Revision")}, {"ExpectedSequence", sequence},
            {"RuntimeId", runtime}, {"Generation", instance.at("Generation")}} : Input;
        if (!Permits(committedInput, *entry, observed, sid, now())) throw winrt::hresult_access_denied();
        if (!Inspect)
        {
            if (CheckCancellation) CheckCancellation();
            admittedEntry = *entry;
            (*entry)["RequestSequence"] = sequence + 1;
        }
    }, false, 1000, [&]()
    {
        if (Inspect) return;
        // The sequence is durable before an owner sees the request. Keep the
        // catalog lock while checking expiry again and sending the fixed verb.
        // Timeouts don't roll back admission or authorize automatic retries.
        if (CheckCancellation) CheckCancellation();
        running();
        if (!Alive(worker) || !Permits(committedInput, admittedEntry, observed, sid, now()))
            throw winrt::hresult_access_denied();
        auto reply = RequestRuntimeControlFromOwner(snapshotPath,
            {{"Version", 1}, {"Command", "DelegatedShutdown"}, {"ExpectedInstance", instance},
                {"Request", {{"SubmitBeforeTick", ::GetTickCount64() + 4000}, {"ExpiresUnix", expires},
                    {"ServiceProcessId", ::GetCurrentProcessId()},
                    {"ServiceCreationTime", RuntimeControlDetail::CreationTime(::GetCurrentProcess())}}}}, owner, 4500);
        if (!reply.at("Success").get<bool>()) NanaBox::RuntimeErrors::ThrowResponse(reply);
        if (!reply.at("Submitted").get<bool>()) throw winrt::hresult_error(E_UNEXPECTED);
    });
    return committedInput;
}

nlohmann::json NanaBox::ReadRuntimeGuestFilesystemInventory(std::wstring const& Root,
    std::wstring const& Name,HANDLE CallerToken,std::uint32_t Offset,
    std::function<void()> const& CheckCancellation)
{
    if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
    auto Sid = RuntimeInteractiveUserSid(CallerToken);

    auto Deadline=::GetTickCount64()+5000;
    auto Check=[&]()
    {
        if(CheckCancellation)CheckCancellation();
        if(::GetTickCount64()>=Deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    };
    Catalog Store(Root,Name);
    auto Service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
    auto RequireRunning=[&]()
    {
        SERVICE_STATUS Status{};winrt::check_bool(::QueryServiceStatus(Service.get(),&Status));
        if(Status.dwCurrentState!=SERVICE_RUNNING)throw winrt::hresult_access_denied();
    };
    RequireRunning();auto DirectoryGuard=Store.Check();
    Json Machines;
    Store.Edit([&](Json& Data){Machines=Data.at("Machines");},false,1000);
    Check();
    auto Page=BuildGuestFilesystemInventoryPage(Machines,Sid,Offset,[&](std::string const& Id)
    {
        // Reuse the existing protected snapshot, SCM, actual owner PID/FILETIME,
        // final epoch and final approval checks. Catalog Phase is not proof.
        return ReadRuntimeGuestFilesystemState(Root,Name,Id,CallerToken);
    },Check);
    Store.Edit([&](Json& Data){ConfirmGuestFilesystemInventoryPolicy(Data.at("Machines"),Sid,Page);},false,1000);
    RequireRunning();Check();
    return Page;
}

nlohmann::json NanaBox::DiscoverRuntimeServiceMachines()
{
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    ServiceHandle manager(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE | SC_MANAGER_CONNECT));
    winrt::check_bool(bool(manager));
    Json rows = Json::array(), serviceRows = Json::array(), failures = Json::array(), diagnostics = Json::array();
    DWORD resume = 0;
    auto deadline = ::GetTickCount64() + 3000;
    for (;;)
    {
        std::vector<BYTE> buffer(256 * 1024);
        DWORD needed = 0, count = 0;
        auto success = ::EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
            SERVICE_STATE_ALL, buffer.data(), static_cast<DWORD>(buffer.size()), &needed, &count, &resume, nullptr);
        auto error = success ? ERROR_SUCCESS : ::GetLastError();
        if (!success && error != ERROR_MORE_DATA) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        auto services = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
        for (DWORD index = 0; index < count; ++index)
        {
            auto name = std::wstring(services[index].lpServiceName);
            if (name != L"NanaBox.Runtime" && name.rfind(L"NanaBox.Runtime.Test-", 0) != 0) continue;
            try
            {
                ServiceHandle service(::OpenServiceW(manager.get(), name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS));
                winrt::check_bool(bool(service));
                DWORD bytes = 0;
                ::QueryServiceConfigW(service.get(), nullptr, 0, &bytes);
                if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes > 65536 || bytes < sizeof(QUERY_SERVICE_CONFIGW))
                    throw winrt::hresult_access_denied();
                std::vector<BYTE> configBuffer(bytes);
                auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(configBuffer.data());
                winrt::check_bool(::QueryServiceConfigW(service.get(), config, bytes, &bytes));
                int argc = 0;
                auto argv = ::CommandLineToArgvW(config->lpBinaryPathName, &argc);
                winrt::check_pointer(argv);
                auto free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(argv); });
                if (argc != 4 || ::wcscmp(argv[1], L"--runtime-service") || ::_wcsicmp(argv[3], name.c_str()))
                    throw winrt::hresult_access_denied();
                Catalog store(argv[2], name);
                auto configuredImage = ValidateServiceRegistration(store, service.get());
                auto data = store.Edit([](Json&) {}, false, 250);
                if (data.at("Machines").size() > 4096) throw winrt::hresult_invalid_argument();
                auto state = ServiceState(service.get());
                auto serviceState = state.dwCurrentState;
                Json serviceBuild = nullptr, liveImageMatches = nullptr, observedCreation = nullptr;
                if (serviceState == SERVICE_RUNNING && state.dwProcessId)
                {
                    try
                    {
                        auto pid = state.dwProcessId;
                        winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
                        winrt::check_pointer(process.get());
                        auto created = NanaBox::RuntimeControlDetail::CreationTime(process.get());
                        std::wstring image(32768, L'\0');
                        DWORD length = static_cast<DWORD>(image.size());
                        winrt::check_bool(::QueryFullProcessImageNameW(process.get(), 0, image.data(), &length));
                        image.resize(length);
                        auto confirmed = ServiceState(service.get());
                        if (confirmed.dwCurrentState == SERVICE_RUNNING && confirmed.dwProcessId == pid &&
                            ::WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT &&
                            ::_wcsicmp(ValidateServiceRegistration(store, service.get()).c_str(), configuredImage.c_str()) == 0)
                        {
                            observedCreation = created;
                            liveImageMatches = ::_wcsicmp(image.c_str(), configuredImage.c_str()) == 0;
                            auto const& capabilities = data.at("ServiceCapabilities");
                            if (liveImageMatches == true && capabilities.at("ProcessId").get<DWORD>() == pid &&
                                capabilities.at("CreationTime").get<std::uint64_t>() == created)
                                serviceBuild = capabilities.value("RuntimeBuildIdentity", Json(nullptr));
                        }
                    }
                    catch (...) {} // Unreadable/missing live data cannot imply a matching executable or build.
                }
                for (auto const& profile : data.at("Machines"))
                {
                    auto id = CanonicalNativeCheckpointId(profile.at("Id").get<std::string>());
                    auto snapshot = store.Root / (std::wstring(winrt::to_hstring(id)) + L".7b");
                    if (::_wcsicmp(snapshot.c_str(), winrt::to_hstring(profile.at("SnapshotPath").get<std::string>()).c_str()))
                        throw winrt::hresult_access_denied();
                    Json row{{"Id", id}, {"ServiceName", winrt::to_string(name)}, {"Root", winrt::to_string(store.Root.wstring())},
                        {"Name", profile.at("Name")}, {"SourcePath", profile.at("SourcePath")},
                        {"SnapshotPath", winrt::to_string(snapshot.wstring())}, {"Policy", profile.at("Policy")},
                        {"RuntimeBuildIdentity", nullptr}, {"ServiceBuildIdentity", serviceBuild},
                        {"State", "Unknown"}, {"StateVerified", false}, {"PendingAction", profile.value("PendingAction", std::string())}, {"LastError", profile.value("LastError", std::string())}};
                    auto diagnostic = [&](char const* stage, HRESULT result)
                    {
                        row["StateDiagnostic"] = {{"Stage", stage}, {"HResult", static_cast<std::uint32_t>(result)}};
                    };
                    if (PersistedDelegatedColdStart(profile))
                    {
                        diagnostic("DelegatedColdStartDisabled", HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
                        rows.push_back(std::move(row));
                        continue; // no probing or inferring state from persisted markers
                    }
                    auto pid = profile.value("ProcessId", 0UL);
                    if (serviceState == SERVICE_STOPPED)
                        diagnostic("ServiceStopped", HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE));
                    else if (!pid && profile.value("Phase", std::string()) != "Stopped")
                        diagnostic("WorkerUnavailable", HRESULT_FROM_WIN32(ERROR_NOT_READY));
                    if (!pid && profile.value("Phase", std::string()) == "Stopped") row["State"] = "Stopped";
                    if (pid)
                    {
                        try
                        {
                            if (::GetTickCount64() >= deadline) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                            Worker worker; worker.Profile = profile;
                            worker.Process.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
                            if (!worker.Process) winrt::throw_last_error();
                            if (!Alive(worker)) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_NOT_READY));
                            {
                                FILETIME created{}, exited{}, kernel{}, user{};
                                winrt::check_bool(::GetProcessTimes(worker.Process.get(), &created, &exited, &kernel, &user));
                                auto epoch = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                                if (epoch != profile.at("CreationTime").get<std::uint64_t>()) throw winrt::hresult_access_denied();
                                auto budget = WorkspaceRefresh::StatusBudget(::GetTickCount64(), deadline);
                                if (!budget) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                                auto status = Control(worker, "Status", budget);
                                row["RuntimeInstance"] = RuntimeInstanceFromStatus(status);
                                row["RuntimeBuildIdentity"] = status.value("RuntimeBuildIdentity", Json(nullptr));
                                row["State"] = status.at("State").get<std::string>();
                                row["StateVerified"] = true;
                            }
                        }
                        catch (...)
                        {
                            // Never turn an unsuccessful status probe into a Stopped observation.
                            auto result = Mile::WinRT::ToHResultError().code();
                            if (serviceState != SERVICE_STOPPED) diagnostic("WorkerStatus", result);
                            else row["StateDiagnostic"]["WorkerHResult"] = static_cast<std::uint32_t>(result);
                        }
                        if (row.at("StateVerified") == true) row.erase("StateDiagnostic");
                    }
                    if (profile.contains("ForcedStopTarget"))
                    { row["State"] = "Stopping"; row["StateVerified"] = false; }
                    else if (profile.value("PendingAction", std::string()) == "Start" || profile.value("Phase", std::string()) == "Starting")
                    { row["State"] = "Starting"; row["StateVerified"] = false; }
                    else if (profile.value("PendingAction", std::string()) == "Stop")
                    { row["State"] = "Stopping"; row["StateVerified"] = false; }
                    rows.push_back(std::move(row));
                }
                // A verified service is useful even before its first VM is registered.
                serviceRows.push_back({{"ServiceName", winrt::to_string(name)}, {"Root", winrt::to_string(store.Root.wstring())},
                    {"ConfiguredHost", winrt::to_string(configuredImage.parent_path().filename().wstring())},
                    {"State", serviceState == SERVICE_RUNNING ? "Running" : serviceState == SERVICE_STOPPED ? "Stopped" : "Transitioning"},
                    {"ProcessId", state.dwProcessId}, {"ProcessCreationTime", std::move(observedCreation)},
                    {"LiveImageMatches", std::move(liveImageMatches)}, {"LiveBuildIdentity", std::move(serviceBuild)},
                    {"RegisteredCount", data.at("Machines").size()}});
            }
            catch (...)
            {
                auto result = Mile::WinRT::ToHResultError().code();
                failures.push_back(winrt::to_string(name));
                diagnostics.push_back({{"ServiceName", winrt::to_string(name)},
                    {"Stage", "ServiceDiscovery"}, {"HResult", static_cast<std::uint32_t>(result)}});
            }
        }
        if (success) break;
    }
    return {{"Version", 1}, {"Success", true}, {"Services", std::move(serviceRows)}, {"Machines", std::move(rows)},
        {"UnavailableServices", std::move(failures)}, {"Diagnostics", std::move(diagnostics)}};
}

#include "SerialDesktopGrant.h"
#include "RuntimeService.Clone.h"
#include "RuntimeService.OfflineMigration.inl"
#include "RuntimeService.Hosted.h"

nlohmann::json NanaBox::ExecuteRuntimeServiceAction(Json const& Request) try
{
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    if(Request.at("Action")=="Discover")
    {
        if(Request.size()!=1)throw winrt::hresult_invalid_argument();
        return DiscoverRuntimeServiceMachines();
    }
    if(Request.at("Action")=="GuestFilesystemMaintenance")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Operation")throw winrt::hresult_invalid_argument();
        auto operation=Request.at("Operation").get<std::string>();
        if(operation!="Repair"&&operation!="Uninstall"&&operation!="InspectInstall"&&operation!="RecoverInstall"&&operation!="AbortInstall")throw winrt::hresult_invalid_argument();
        return GuestFilesystemMaintenanceRpc::Request(operation=="Repair"?GuestFilesystemHostMaintenanceAction::Repair:operation=="Uninstall"?GuestFilesystemHostMaintenanceAction::Uninstall:operation=="InspectInstall"?GuestFilesystemHostMaintenanceAction::InspectInstall:operation=="RecoverInstall"?GuestFilesystemHostMaintenanceAction::RecoverInstall:GuestFilesystemHostMaintenanceAction::AbortInstall);
    }
    auto Name = winrt::to_hstring(Request.value("ServiceName", "NanaBox.Runtime"));
    auto Root = Request.contains("Root") ? winrt::to_hstring(Request.at("Root").get<std::string>()) : winrt::hstring(DefaultRoot());
    Catalog Store(Root.c_str(), Name.c_str());
    auto Action = Request.at("Action").get<std::string>();
    if (Action == "Install" || Action == "Upgrade")
    {
        for(auto const& [key,value]:Request.items())
            if(key!="Action"&&key!="Root"&&key!="ServiceName"&&!(Action=="Upgrade"&&key=="Confirmed"))
                throw winrt::hresult_invalid_argument(L"Unexpected runtime installation argument.");
        if(Action=="Upgrade")
        {
            if(!Request.contains("Confirmed")||!Request.at("Confirmed").is_boolean()||!Request.at("Confirmed").get<bool>())
                throw winrt::hresult_invalid_argument(L"Confirm upgrading the service and applying the managed virtual machines' configured stop and startup policies.");
            StopForUpgrade(Store);
        }
        Install(Store);return {{"Success",true},{"State","Running"}};
    }
    if (Action == "RemoveService")
    {
        auto Service = OpenService(Store, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
        SERVICE_STATUS Status{}; ::ControlService(Service.get(), SERVICE_CONTROL_STOP, &Status);
        auto Deadline = ::GetTickCount64() + 670000;
        do { winrt::check_bool(::QueryServiceStatus(Service.get(), &Status)); if (Status.dwCurrentState == SERVICE_STOPPED) break; ::Sleep(500); } while (::GetTickCount64() < Deadline);
        if (Status.dwCurrentState != SERVICE_STOPPED) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        winrt::check_bool(::DeleteService(Service.get())); return {{"Success", true}};
    }
    Store.Check();
    if (Action == "ManagedPowerGrantRead" || Action == "ManagedPowerGrantSet" || Action == "ManagedPowerGrantRevoke")
    {
        using namespace NanaBox::ManagedPowerDelegation;
        bool const read = Action == "ManagedPowerGrantRead";
        bool const set = Action == "ManagedPowerGrantSet";
        auto fields = Request;
        fields.erase("Root"); fields.erase("ServiceName");
        if (read) Fields(fields, {"Action", "Id"});
        else if (set) Fields(fields, {"Action", "Id", "SubjectSid", "ExpectedRevision", "ExpiresUnix", "AllowStart", "AllowStop"});
        else Fields(fields, {"Action", "Id", "SubjectSid", "ExpectedRevision"});
        auto id = CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        std::string sid;
        std::uint64_t expected = 0, expiry = 0;
        bool start = false, stop = false;
        if (!read)
        {
            sid = Request.at("SubjectSid").get<std::string>();
            if (!IsGuestFilesystemAccountSid(sid)) throw winrt::hresult_invalid_argument();
            expected = Number(Request.at("ExpectedRevision"));
        }
        if (set)
        {
            (void)ResolveGuestFilesystemUserSid(sid);
            expiry = Number(Request.at("ExpiresUnix"));
            start = Request.at("AllowStart").get<bool>();
            stop = Request.at("AllowStop").get<bool>();
            if (!start && !stop) throw winrt::hresult_invalid_argument(L"Use ManagedPowerGrantRevoke to remove a grant.");
        }
        auto service = OpenService(Store, SERVICE_QUERY_CONFIG);
        Json result;
        Store.Edit([&](Json& data)
        {
            Json* profile = nullptr;
            for (auto& entry : data.at("Machines"))
            {
                if (entry.at("Id") != id) continue;
                if (profile) throw winrt::hresult_access_denied();
                profile = &entry;
            }
            if (!profile || profile->contains("RuntimeRole"))
                throw winrt::hresult_invalid_argument(L"Select a registered managed virtual machine.");
            if (!read) RequireNoPersistedDelegatedColdStart(*profile);
            result = Policy(*profile);
            if (read) return;
            auto now = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            if (now <= 0) throw winrt::hresult_access_denied();
            result = Change(*profile, sid, expected, static_cast<std::uint64_t>(now), expiry, start, stop);
            (*profile)["ManagedPowerDelegation"] = result;
        }, false);
        return {{"Version", 1}, {"Success", true}, {"Id", id}, {"Policy", std::move(result)}};
    }
    if (Action == "SerialDesktopGrant")
    {
        auto fields = Request;
        fields.erase("Root"); fields.erase("ServiceName");
        NanaBox::ManagedPowerDelegation::Fields(fields, {"Action", "Id", "Allow"});
        auto id = CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto allow = Request.at("Allow").get<bool>();
        auto sid = HcsContainers::CallerSid();
        if (!IsGuestFilesystemAccountSid(sid)) throw winrt::hresult_access_denied();
        if (allow) (void)ResolveGuestFilesystemUserSid(sid);
        auto service = OpenService(Store, SERVICE_QUERY_CONFIG);
        Store.Edit([&](Json& data)
        {
            Json* profile = nullptr;
            for (auto& row : data.at("Machines")) if (row.at("Id") == id)
            {
                if (profile) throw winrt::hresult_access_denied();
                profile = &row;
            }
            if (!profile || profile->contains("RuntimeRole"))
                throw winrt::hresult_invalid_argument(L"Select a registered managed virtual machine.");
            RequireNoPersistedDelegatedColdStart(*profile);
            using Decision = NanaBox::SerialDesktopGrant::Decision;
            switch (NanaBox::SerialDesktopGrant::Decide(*profile, sid, allow))
            {
            case Decision::Keep: break;
            case Decision::Set: (*profile)["SerialDesktopSid"] = sid; break;
            case Decision::Clear: profile->erase("SerialDesktopSid"); break;
            case Decision::OtherAccount:
                throw winrt::hresult_access_denied(L"This VM has a grant for a different account. Use the existing administrator registration workflow to replace it explicitly.");
            default:
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                    L"Stop the registered VM and finish pending actions before changing serial console authorization.");
            }
        }, false);
        return {{"Version", 1}, {"Success", true}, {"Id", id}, {"Allowed", allow}};
    }
    if(Action=="HcsHostedParentResolve")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Selection"&&key!="Root"&&key!="ServiceName")
            throw winrt::hresult_invalid_argument();
        Json binding;auto parent=ResolveHostedParent(Store,HostedSystems::Selection::Parse(Request.at("Selection")),&binding);
        return {{"Version",1},{"Success",true},{"Parent",parent.Describe()},{"CreatorBinding",std::move(binding)},{"GuestStorageAdmissionRequired",true}};
    }
    if(Request.contains("Id")&&Action!="Start"&&Action!="Stop"&&Action!="Unregister"&&Action!="Policy"&&
        Action!="GuestRuntimeStatus"&&Action!="HcsHostedParentResolve")
    {
        auto selectedId=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        Store.Edit([&](Json& data){for(auto const& profile:data.at("Machines"))if(profile.at("Id")==selectedId&&
            profile.value("RuntimeRole",std::string())=="WcowUtilityVm")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This utility-VM role uses its typed registration and lifecycle controls.");},false);
    }
    if(Action=="CloneStopped"||Action=="CloneStoppedPlan")return ExecuteStoppedCloneBroker(Store,Request,Action=="CloneStoppedPlan");
    if(Action=="HcsMigrationOfflinePreflight")return ExecuteOfflineMigrationPreflight(Store,Request);
    if (Action == "RefreshConfiguration") return RefreshRuntimeServiceConfiguration(Store, Request);
    if (Action == "List") { auto Data = Store.Edit([](Json&) {}); Data["Success"] = true; return Data; }
    if(Action=="SaveConfigurationAndReload"||Action=="ReloadConfiguration"||Action=="GuestProcess"||Action=="GuestProcessStatus"||Action=="GuestRuntimeStatus"||Action=="HcsClone"||Action=="HcsCloneStatus"||
        Action=="HcsMigration"||Action=="HcsMigrationStatus"||Action=="GuestCrash"||Action=="HcsWerReport"||Action=="VirtualPci"||Action=="GuestNetworkIPv4"||Action=="GuestToolMedia")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Id"&&key!="Request"&&
            key!="ExpectedInstance"&&key!="Root"&&key!="ServiceName"&&
            !((Action=="ReloadConfiguration"||Action=="SaveConfigurationAndReload")&&key=="ExpectedConfigurationContent")&&
            !(Action=="SaveConfigurationAndReload"&&key=="DesiredConfiguration"))throw winrt::hresult_invalid_argument(L"Unexpected runtime management argument.");
        bool saveReload=Action=="SaveConfigurationAndReload";
        bool reload=Action=="ReloadConfiguration"||saveReload;
        if(saveReload&&!Request.at("DesiredConfiguration").is_object())throw winrt::hresult_invalid_argument();
        if(reload && (Request.contains("Request") || !Request.contains("ExpectedInstance") ||
            !Request.at("ExpectedConfigurationContent").is_string()))throw winrt::hresult_invalid_argument();
        bool clone=Action=="HcsClone"||Action=="HcsCloneStatus";
        bool migration=Action=="HcsMigration"||Action=="HcsMigrationStatus";
        bool crash=Action=="GuestCrash",wer=Action=="HcsWerReport",pci=Action=="VirtualPci";
        bool guestMedia=Action=="GuestToolMedia";
        bool guestIPv4=Action=="GuestNetworkIPv4";
        bool statusOnly=Action=="GuestProcessStatus"||Action=="GuestRuntimeStatus"||Action=="HcsCloneStatus"||Action=="HcsMigrationStatus";
        if(!statusOnly && !reload)
        {
            if(clone)(void)HcsClones::Parse(Request.at("Request"));
            else if(migration)(void)HcsMigration::Parse(Request.at("Request"));
            else if(crash)(void)HcsGuestCrash::Parse(Request.at("Request"));
            else if(wer)HcsWerReports::ValidateRequest(Request.at("Request"));
            else if(pci)VirtualPciLive::Validate(Request.at("Request"));
            else if(guestMedia)RuntimeControlDetail::ValidateGuestMediaRequest(Request.at("Request"));
            else if(guestIPv4)RuntimeControlDetail::ValidateGuestIPv4Request(Request.at("Request"));
            else (void)HcsWorkflows::ParseProcessRequest(Request.at("Request"));
        }
        else if(statusOnly && (Request.contains("Request")||Request.contains("ExpectedInstance")))throw winrt::hresult_invalid_argument();
        auto deadline=::GetTickCount64()+(pci?90000:guestIPv4?45000:30000);
        auto remaining=[&]()->DWORD
        {auto now=::GetTickCount64();if(now>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));return static_cast<DWORD>(deadline-now);};
        auto id=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);Json profile;unsigned count=0;
        Store.Edit([&](Json& data)
        {for(auto const& item:data.at("Machines"))if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id){profile=item;++count;}},false,1000);
        if(count!=1)throw winrt::hresult_access_denied(L"The managed VM identity is missing or ambiguous.");
        RequireNoPersistedDelegatedColdStart(profile);
        auto snapshot=Store.Root/(winrt::to_hstring(profile.at("Id").get<std::string>()).c_str()+std::wstring(L".7b"));
        if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto snapshotGuard=RequireProtectedStorage(snapshot);
        auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
        if(!profile.value("PendingAction",std::string()).empty())
            throw winrt::hresult_error(E_PENDING,L"Finish the queued runtime action before process work.");
        Worker worker;
        if(Adopt(Store,profile,worker,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)&&Alive(worker))
        {
            auto status=Control(worker,"Status",(std::min)(1000UL,remaining()));auto instance=RuntimeInstanceFromStatus(status);
            if(profile.contains("WcowOwnerSid"))RequireHostedRuntimeIdentity(configuration,status);
            else RequireRuntimeHcsIdentity(configuration,status);
            if(statusOnly){status["Success"]=true;status["Instance"]=instance;return status;}
            if(!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"Refresh the exact live runtime instance before process work.");
            if(Request.contains("ExpectedInstance"))RuntimeControlDetail::RequireInstance(Request.at("ExpectedInstance"),instance);
            FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(worker.Process.get(),&created,&exited,&kernel,&user));
            RuntimeControlOwner owner{::GetProcessId(worker.Process.get()),(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime};
            if(saveReload) return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command","SaveConfigurationAndReload"},
                {"ExpectedInstance",instance},{"ExpectedConfigurationContent",Request.at("ExpectedConfigurationContent")},
                {"DesiredConfiguration",Request.at("DesiredConfiguration")}},owner,remaining());
            if(reload) return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command","Reload"},
                {"ExpectedInstance",instance},{"ExpectedConfigurationContent",Request.at("ExpectedConfigurationContent")}},owner,remaining());
            return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command",clone?"HcsClone":migration?"HcsMigration":crash?"GuestCrash":wer?"HcsWerReport":pci?"VirtualPci":guestMedia?"GuestToolMedia":guestIPv4?"GuestNetworkIPv4":"GuestProcess"},
                {"ExpectedInstance",instance},{"Request",Request.at("Request")}},owner,remaining());
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"The managed runtime is not available; process work never starts or replaces it.");
    }
    if(Action=="NativeCheckpoint")
    {
        char const* checkpointStage="parse checkpoint request";
        try
        {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Id"&&key!="Request"&&
            key!="ExpectedInstance"&&key!="Root"&&key!="ServiceName")throw winrt::hresult_invalid_argument(L"Unexpected checkpoint management argument.");
        auto command=ParseNativeCheckpointRequest(Request.at("Request"));
        auto deadline=::GetTickCount64()+(command.Action==NativeCheckpointAction::List?command.PageTimeoutMilliseconds:300000);
        auto remaining=[&]()->DWORD
        {auto now=::GetTickCount64();if(now>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));return static_cast<DWORD>(deadline-now);};
        checkpointStage="resolve registered checkpoint profile";
        auto id=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);Json profile;unsigned count=0;
        Store.Edit([&](Json& data)
        {for(auto const& item:data.at("Machines"))if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id){profile=item;++count;}},false,1000);
        if(count!=1)throw winrt::hresult_access_denied(L"The managed VM identity is missing or ambiguous.");
        RequireNoPersistedDelegatedColdStart(profile);
        auto snapshot=Store.Root/(winrt::to_hstring(profile.at("Id").get<std::string>()).c_str()+std::wstring(L".7b"));
        if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto snapshotGuard=RequireProtectedStorage(snapshot);
        auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
        if(command.Action!=NativeCheckpointAction::List&&!profile.value("PendingAction",std::string()).empty())
            throw winrt::hresult_error(E_PENDING,L"Finish the queued runtime action before checkpoint work.");
        checkpointStage="verify checkpoint runtime owner";
        Worker worker;
        if(Adopt(Store,profile,worker,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)&&Alive(worker))
        {
            auto status=Control(worker,"Status",(std::min)(1000UL,remaining()));auto instance=RuntimeInstanceFromStatus(status);
            RequireRuntimeHcsIdentity(configuration,status);
            if(command.Action!=NativeCheckpointAction::List&&!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"Refresh the exact live runtime instance before checkpoint work.");
            if(Request.contains("ExpectedInstance"))RuntimeControlDetail::RequireInstance(Request.at("ExpectedInstance"),instance);
            FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(worker.Process.get(),&created,&exited,&kernel,&user));
            RuntimeControlOwner owner{::GetProcessId(worker.Process.get()),(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime};
            return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command","NativeCheckpoint"},
                {"ExpectedInstance",instance},{"Request",Request.at("Request")}},owner,remaining());
        }
        if(Request.contains("ExpectedInstance"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The selected runtime exited; refresh before continuing.");
        if(PossibleOwnedWorker(profile)||OwnedByAnotherFrontend(profile))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The runtime owner is unavailable; it was not replaced for checkpoint work.");
        // Metadata reads and stopped storage transactions never launch a VM.
        // Mutations independently reacquire VM ownership and reject live HCS.
        checkpointStage="construct stopped checkpoint runtime";
        VirtualMachineRuntime stopped(snapshot.wstring());
        (void)remaining();
        checkpointStage="execute stopped checkpoint request";
        auto result=stopped.ExecuteNativeCheckpointRequest(Request.at("Request"),{});result["Instance"]=nullptr;return result;
        }
        catch(...) {RuntimeErrors::Rethrow("NativeCheckpoint",checkpointStage);}
    }

    if(Action=="RegisterWcowUtilityVm")
    {
        for(auto const& item:Request.items())
            if(item.key()!="Action"&&item.key()!="Root"&&item.key()!="ServiceName"&&item.key()!="Name"&&
                item.key()!="Scope"&&item.key()!="BaseLayerId"&&item.key()!="MemoryMB"&&item.key()!="ProcessorCount")
                throw winrt::hresult_invalid_argument();
        auto caller=HcsContainers::CallerSid();if(caller=="S-1-5-18")throw winrt::hresult_access_denied();
        auto settings=WcowCreator::Configuration::Parse({{"BaseLayerId",Request.at("BaseLayerId")}});
        auto name=Request.at("Name").get<std::string>();
        if(name.empty()||name.size()>128||name.find('\0')!=name.npos)throw winrt::hresult_invalid_argument();
        auto const& scope=Request.at("Scope");auto kind=scope.at("Kind").get<std::string>();std::string ns;
        if(kind=="Global")HcsContainers::Fields(scope,{"Kind"});
        else if(kind=="Scoped"){HcsContainers::Fields(scope,{"Kind","NamespaceId"});ns=HcsContainers::Id(scope.at("NamespaceId"));HcsNamespaceApi::Instance().RequireScopedSupport();HcsContainers::RequireNamespace(ns);}
        else throw winrt::hresult_invalid_argument();
        auto memory=HcsLayers::Unsigned(Request.at("MemoryMB"));auto processors=HcsLayers::Unsigned(Request.at("ProcessorCount"));
        if(processors>64)throw winrt::hresult_invalid_argument();
        (void)WcowCreator::Document("validate","owned-boot","owned-scratch",memory,static_cast<std::uint32_t>(processors));
        {
            HcsLayers::Store layers;auto catalog=layers.Read();bool found=false;
            for(auto const& row:catalog.Snapshot().at("Layers"))if(row.at("Id")==settings.BaseLayerId)
            {if(row.at("Kind")!="ReadOnly"||row.at("Phase")!="Ready")throw winrt::hresult_access_denied();found=true;}
            if(!found)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            auto pin=layers.PinOwnedDirectory(layers.ReadWitness(settings.BaseLayerId));
        }
        auto guard=Store.Check();auto id=HcsNamespaceIdentity::NewKernelId();
        auto snapshot=Store.Root/(winrt::to_hstring(id).c_str()+std::wstring(L".7b"));
        auto identity=HcsNamespaceIdentity{ns,HcsNamespaceIdentity::NewKernelId()};
        Json config={{"NanaBox",{{"Type","VirtualMachine"},{"Version",8},{"GuestType","Windows"},{"Name",name},
            {"HcsIdentity",identity.Describe()},{"ProcessorCount",processors},{"MemorySize",memory},{"WcowUtilityVm",settings.Describe()}}}};
        // Publish snapshot first with create-new semantics; an unknown outcome
        // retains it. No caller JSON supplies OwnerSid or a native kernel ID.
        if(::GetFileAttributesW(snapshot.c_str())!=INVALID_FILE_ATTRIBUTES)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
        {
            Descriptor security;auto attributes=security.Attributes();auto bytes=std::string("\xEF\xBB\xBF")+config.dump(2);
            winrt::handle file(::CreateFileW(snapshot.c_str(),GENERIC_WRITE,0,&attributes,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            for(DWORD offset=0;offset<bytes.size();)
            {DWORD written=0;winrt::check_bool(::WriteFile(file.get(),bytes.data()+offset,static_cast<DWORD>(bytes.size()-offset),&written,nullptr));
                if(!written)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));offset+=written;}
            winrt::check_bool(::FlushFileBuffers(file.get()));
        }
        Protect(snapshot);
        Store.Edit([&](Json& data)
        {
            data["Machines"].push_back({{"Id",id},{"Name",name},{"SourcePath",winrt::to_string(snapshot.wstring())},
                {"SnapshotPath",winrt::to_string(snapshot.wstring())},{"WorkingDirectory",winrt::to_string(Store.Root.wstring())},
                {"Policy",NormalizePolicy({{"StartAction","Nothing"},{"StopAction","TurnOff"}})},
                {"RuntimeRole","WcowUtilityVm"},{"WcowOwnerSid",caller},{"WcowConfiguration",settings.Describe()},
                {"PendingAction",""},{"RequestSequence",0},{"WasRunning",false},{"Phase","Stopped"},{"ProcessId",0}});
        });
        return {{"Success",true},{"Id",id},{"RuntimeRole","WcowUtilityVm"}};
    }

    if (Action == "Register")
    {
        wchar_t const* registrationStage=L"artifact publication guard";
        try
        {
        // Publish source/snapshot references under the same global lifetime
        // used by reclamation. Never acquire VM ownership under this lock.
        CheckpointArtifactStore::Guard artifactPublication;
        registrationStage=L"source path and policy";
        auto Source = ::GetAbsolutePath(winrt::to_hstring(Request.at("ConfigurationPath").get<std::string>()).c_str());
        auto Policy = NormalizePolicy(Request.value("Policy", Json::object()));
        std::string desktopSid;
        auto updateDesktopAuthorization = Request.contains("AuthorizeRegistrarSerialConsole");
        if (Request.value("AuthorizeRegistrarSerialConsole", false))
        {
            desktopSid = HcsContainers::CallerSid();
            if (!IsGuestFilesystemAccountSid(desktopSid)) throw winrt::hresult_access_denied();
            (void)ResolveGuestFilesystemUserSid(desktopSid);
        }
        registrationStage=L"read source configuration";
        auto Content = ::ReadAllTextFromUtf8TextFile(Source);
        registrationStage=L"deserialize source configuration";
        auto Configuration = NanaBox::DeserializeConfiguration(Content);
        if(Configuration.WcowUtilityVm.Configured)throw winrt::hresult_invalid_argument(L"Use RegisterWcowUtilityVm so the original authenticated owner and typed role are retained.");
        registrationStage=L"open artifact registry";
        CheckpointArtifactRegistry artifactRegistry;auto workingDirectory=Fs::path(Source).parent_path().wstring();
        registrationStage=L"validate source configuration publication (RequireCheckpointConfigurationPublication)";
        RequireCheckpointConfigurationPublication(Source,Configuration,workingDirectory);
        registrationStage=L"enroll source configuration (CheckpointArtifactRegistry::EnrollConfiguration)";
        artifactRegistry.EnrollConfiguration(Source,workingDirectory);
        registrationStage=L"inspect imported disk reference chains";
        RegisterCheckpointConfigurationImports(artifactRegistry,Source,Configuration,workingDirectory);
        registrationStage=L"register directory exposures";
        RegisterCheckpointConfigurationExposures(artifactRegistry,Configuration,workingDirectory);
        registrationStage=L"acquire source reference lease";
        auto sourceLease=artifactRegistry.AcquireReferences(Source,ExistingCheckpointConfigurationReferences(Configuration,workingDirectory),"Creation");
        auto releaseReferences=Mile::ScopeExitTaskHandler([&](){try{artifactRegistry.ReleaseStoppedReferences(sourceLease);}catch(...){}});
        std::string Id;
        registrationStage=L"edit runtime profile store";
        Store.Edit([&](Json& Data)
        {
            for (auto& Entry : Data["Machines"])
                if (::_wcsicmp(winrt::to_hstring(Entry.at("SourcePath").get<std::string>()).c_str(), Source.c_str()) == 0)
                {
                    auto registered=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
                        winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str()));
                    if(registered.HcsIdentity.KernelName(registered.Name)!=Configuration.HcsIdentity.KernelName(Configuration.Name)||
                        !NanaBox::SameHcsNamespaceIdentity(registered.HcsIdentity,Configuration.HcsIdentity))
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Unregister the old worker identity before registering a different HCS identity at this path.");
                    RequireNoPersistedDelegatedColdStart(Entry);
                    Id = Entry.at("Id"); Entry["Policy"] = Policy;
                    if (updateDesktopAuthorization)
                    {
                        if (Entry.value("Phase", "") != "Stopped" || Entry.value("ProcessId", 0UL))
                            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                                L"Stop the runtime before changing its serial console authorization.");
                        if (desktopSid.empty()) Entry.erase("SerialDesktopSid");
                        else Entry["SerialDesktopSid"] = desktopSid;
                    }
                    return;
                }
            for (auto const& Entry : Data["Machines"])
            {
                auto registered=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
                    winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str()));
                if (NanaBox::RuntimeVmMutexName(registered.HcsIdentity.KernelName(registered.Name)) ==
                    NanaBox::RuntimeVmMutexName(Configuration.HcsIdentity.KernelName(Configuration.Name)))
                    throw winrt::hresult_invalid_argument(L"This persistent HCS kernel identity is already registered.");
            }
            registrationStage=L"allocate profile identity";
            GUID Guid{}; winrt::check_hresult(::CoCreateGuid(&Guid)); Id = winrt::to_string(::FromGuid(Guid));
            auto Snapshot = Store.Root / (winrt::to_hstring(Id).c_str() + std::wstring(L".7b"));
            registrationStage=L"validate snapshot publication";
            CheckpointMaintenance::RequireFileAllowed(Snapshot.wstring());
            registrationStage=L"write and protect configuration snapshot";
            ::WriteAllTextToUtf8TextFile(Snapshot.wstring(), Content.substr(3)); Protect(Snapshot);
            Data["Machines"].push_back({{"Id", Id}, {"Name", Configuration.Name}, {"SourcePath", winrt::to_string(Source)}, {"SnapshotPath", winrt::to_string(Snapshot.wstring())},
                {"WorkingDirectory", winrt::to_string(Fs::path(Source).parent_path().wstring())}, {"Policy", Policy},
                {"SerialDesktopSid", desktopSid}, {"PendingAction", ""}, {"RequestSequence", 0}, {"WasRunning", false}, {"Phase", "Stopped"}, {"ProcessId", 0}});
        });
        registrationStage=L"enroll protected configuration snapshot";
        artifactRegistry.EnrollConfiguration((Store.Root/(winrt::to_hstring(Id).c_str()+std::wstring(L".7b"))).wstring(),workingDirectory);
        return {{"Success", true}, {"Id", Id}};
        }
        catch(...)
        {
            NanaBox::RuntimeErrors::Rethrow("Register", winrt::to_string(registrationStage).c_str());
        }
    }
    if (Action == "PreviewScopedGuestFilesystemShare")
    {
        using namespace NanaBox::ScopedGuestFilesystemShare;
        for (auto const& [key, value] : Request.items())
        {
            (void)value;
            if (key != "Action" && key != "Root" && key != "ServiceName" && key != "Share")
                throw winrt::hresult_invalid_argument(L"Unexpected scoped share preview argument.");
        }
        auto const& share = Request.at("Share");
        if (!share.is_object() || (share.contains("Enabled") && !share.at("Enabled").is_boolean()))
            throw winrt::hresult_invalid_argument(L"Invalid scoped share preview.");
        if (!share.value("Enabled",false))
        {
            auto result=Preview(share,ExistingApproval{}, {});
            result["Success"]=true;
            return result;
        }
        auto id=CanonicalNativeCheckpointId(share.at("VmId").get<std::string>());
        auto registration=OpenService(Store,SERVICE_QUERY_CONFIG);
        std::set<std::string> local;
        for(auto const& choice:LocalGuestFilesystemUsers())local.emplace(choice.Sid);
        Json result;
        Store.Edit([&](Json const& catalog)
        {
            Json const* profile=nullptr;
            for(auto const& row:catalog.at("Machines"))if(CanonicalNativeCheckpointId(row.at("Id").get<std::string>())==id)
            {
                if(profile)throw winrt::hresult_access_denied();
                profile=&row;
            }
            if(!profile||profile->contains("RuntimeRole"))throw winrt::hresult_access_denied();
            auto const& approval=profile->at("GuestFilesystemApproval");
            if(!approval.is_object()||approval.size()!=2)throw winrt::hresult_access_denied();
            auto const revision=GuestFilesystemApprovalRevision(approval.at("Revision"));
            auto access=ToGuestFilesystemAccess(approval.at("Access"));
            NanaBox::ValidateGuestFilesystemAliasReservation(catalog.at("Machines"),profile->at("Id").get<std::string>(),access);
            result=Preview(share,ExistingApproval{id,access.Alias,revision,access.Enabled,access.ReadOnly,
                std::move(access.AuthorizedUserSids)},local);
        },false);
        result["Success"]=true;
        return result;
    }
    if (Action == "InspectScopedGuestFilesystemShare" || Action == "StageScopedGuestFilesystemShare" ||
        Action == "RevokeScopedGuestFilesystemShare")
    {
        using namespace NanaBox::ScopedGuestFilesystemShare;
        bool const stage=Action=="StageScopedGuestFilesystemShare";
        bool const revoke=Action=="RevokeScopedGuestFilesystemShare";
        for(auto const& [key,value]:Request.items())
        {
            (void)value;
            if(key!="Action"&&key!="Root"&&key!="ServiceName"&&key!="Id"&&
                !((stage||revoke)&&key=="ExpectedStageRevision")&&!(stage&&key=="Share"))
                throw winrt::hresult_invalid_argument(L"Unexpected scoped share argument.");
        }
        auto const id=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto registration=OpenService(Store,SERVICE_QUERY_CONFIG);
        std::set<std::string> local;
        if(stage)for(auto const& choice:LocalGuestFilesystemUsers())local.emplace(choice.Sid);
        auto const actor=(stage||revoke)?HcsContainers::CallerSid():std::string{};
        FILETIME time{};
        if(stage||revoke)::GetSystemTimeAsFileTime(&time);
        auto const stamp=(static_cast<std::uint64_t>(time.dwHighDateTime)<<32)|time.dwLowDateTime;
        Json result;
        Store.Edit([&](Json& catalog)
        {
            Json* profile=nullptr;
            for(auto& row:catalog.at("Machines"))if(CanonicalNativeCheckpointId(row.at("Id").get<std::string>())==id)
            {
                if(profile)throw winrt::hresult_access_denied();
                profile=&row;
            }
            if(!profile||profile->contains("RuntimeRole"))throw winrt::hresult_access_denied();
            ExistingApproval current{};
            auto const approval=profile->value("GuestFilesystemApproval",Json());
            if(stage)
            {
                RequireNoPersistedDelegatedColdStart(*profile);
                if(!approval.is_object()||approval.size()!=2)throw winrt::hresult_access_denied();
                auto const revision=GuestFilesystemApprovalRevision(approval.at("Revision"));
                auto access=ToGuestFilesystemAccess(approval.at("Access"));
                NanaBox::ValidateGuestFilesystemAliasReservation(catalog.at("Machines"),profile->at("Id").get<std::string>(),access);
                current={id,access.Alias,revision,access.Enabled,access.ReadOnly,std::move(access.AuthorizedUserSids)};
            }
            else if(!revoke&&approval.is_object()&&approval.size()==2&&approval.contains("Revision")&&approval.contains("Access"))
            {
                try
                {
                    auto access=ToGuestFilesystemAccess(approval.at("Access"));
                    auto revision=GuestFilesystemApprovalRevision(approval.at("Revision"));
                    current={id,access.Alias,revision,access.Enabled,access.ReadOnly,std::move(access.AuthorizedUserSids)};
                }
                catch(std::exception const&) { current.Revision=0; }
            }
            auto prior=profile->value("ScopedGuestFilesystemShareStage",Json());
            if(stage||revoke)
            {
                prior=UpdateStage(prior,Request.at("ExpectedStageRevision"),stage?Request.at("Share"):Json(),
                    revoke,current,local,actor,stamp);
                (*profile)["ScopedGuestFilesystemShareStage"]=prior;
            }
            result=StageSummary(prior,current.Revision);
            if(!prior.is_null())result["Audit"]=prior.at("Audit");
            if(result.at("ApprovalCurrent")==true)result["RequestedPolicy"]=prior.at("Policy");
            if(!stage&&!revoke)
            {
                auto const eligibility=InspectHostExportEligibility(prior,current);
                result["HostExportBlocker"]=HostExportBlocker(eligibility);
                result["DedicatedExportVerified"]=false;
                if(eligibility==HostExportEligibility::InvalidStage)result.erase("RequestedPolicy");
            }
        },false);
        result["Id"]=id;
        result["Success"]=true;
        return result;
    }
    if (Action == "ApproveGuestFilesystemAccess" || Action == "RevokeGuestFilesystemAccess")
    {
        for (auto Item = Request.begin(); Item != Request.end(); ++Item)
            if (Item.key() != "Action" && Item.key() != "ServiceName" && Item.key() != "Root" && Item.key() != "Id" &&
                Item.key() != "ExpectedRevision" && !(Action == "ApproveGuestFilesystemAccess" && Item.key() == "Access"))
                throw winrt::hresult_invalid_argument(L"Unexpected guest filesystem approval argument.");
        auto RegistrationGuard = OpenService(Store, SERVICE_QUERY_CONFIG);
        // Never promote preferences in a user-writable .7b file implicitly.
        // This explicit administrative operation updates protected metadata.
        auto Id = Request.at("Id").get<std::string>();
        if ((Id.size() != 36 && Id.size() != 38) || winrt::guid(Id) == winrt::guid{})
            throw winrt::hresult_invalid_argument(L"Invalid managed virtual machine identifier.");
        GuestFilesystemAccessConfiguration Access;
        if (Action == "ApproveGuestFilesystemAccess")
        {
            Access = ToGuestFilesystemAccess(Request.at("Access"));
            if (!Access.Enabled) throw winrt::hresult_invalid_argument(L"Use the revoke operation to disable guest file access.");
            for (auto const& Sid : Access.AuthorizedUserSids) (void)ResolveGuestFilesystemUserSid(Sid);
        }
        auto Expected = Request.at("ExpectedRevision");
        (void)GuestFilesystemApprovalRevision(Expected);
        bool Found = false; Json Approval;
        Store.Edit([&](Json& Data)
        {
            for (auto& Entry : Data["Machines"]) if (Entry.at("Id") == Id)
            {
                RequireNoPersistedDelegatedColdStart(Entry);
                if (Access.Enabled)
                {
                    auto Snapshot = Fs::path(winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str());
                    auto ExpectedPath = Store.Root / (winrt::to_hstring(Id).c_str() + std::wstring(L".7b"));
                    if (::_wcsicmp(Snapshot.c_str(), ExpectedPath.c_str()))
                        throw winrt::hresult_access_denied(L"The approved configuration does not belong to this runtime service.");
                    auto SnapshotGuard = RequireProtectedStorage(Snapshot);
                    // Validate the approved snapshot without substituting other
                    // VM settings. Revocation never depends on this file's health.
                    (void)DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Snapshot.wstring()));
                }
                try { Approval = UpdateGuestFilesystemApproval(Entry.value("GuestFilesystemApproval", Json()), Expected, Access); }
                catch (GuestFilesystemApprovalConflict const&)
                { throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Guest file access approval changed; reload it before applying changes."); }
                try {ValidateGuestFilesystemAliasReservation(Data.at("Machines"),Entry.at("Id").get<std::string>(),Access);}
                catch(GuestFilesystemAliasConflict const&)
                {throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME),L"Another virtual machine already uses this guest file access name.");}
                Entry["GuestFilesystemApproval"] = Approval; Found = true; break;
            }
        });
        if (!Found) throw winrt::hresult_invalid_argument(L"Managed virtual machine was not found.");
        return {{"Success", true}, {"Id", Id}, {"GuestFilesystemApproval", Approval}, {"Applied", false}};
    }
    if (Action == "Start" || Action == "Stop" || Action == "Policy" || Action == "Unregister")
    {
        // Verify SCM ownership before recording an operation that a later
        // supervisor could execute, not only when waking the service afterward.
        auto RegistrationGuard = OpenService(Store, SERVICE_QUERY_CONFIG |
            (Action=="Unregister"?SERVICE_QUERY_STATUS|SERVICE_USER_DEFINED_CONTROL:0));
        winrt::handle capabilityProcess;
        DWORD capabilityPid=0;std::uint64_t capabilityCreation=0;
        if(Action=="Unregister")
        {
            for(auto const& [key,value]:Request.items())
                if(key!="Action"&&key!="Root"&&key!="ServiceName"&&key!="Id")throw winrt::hresult_invalid_argument();
            auto state=ServiceState(RegistrationGuard.get());
            if(state.dwCurrentState!=SERVICE_RUNNING||!state.dwProcessId)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                    L"Start or upgrade this runtime service to a version supporting safe VM unregistration before removing a registration.");
            capabilityPid=state.dwProcessId;
            capabilityProcess.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,capabilityPid));
            winrt::check_pointer(capabilityProcess.get());
            FILETIME created{},exited{},kernel{},user{};
            winrt::check_bool(::GetProcessTimes(capabilityProcess.get(),&created,&exited,&kernel,&user));
            capabilityCreation=(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime;
        }
        auto Id = Request.at("Id").get<std::string>(); bool Found = false;
        Store.Edit([&](Json& data)
        {
            for (auto const& row : data.at("Machines")) if (row.at("Id") == Id)
                RequireNoPersistedDelegatedColdStart(row);
        }, false);
        std::unique_ptr<NanaBox::HcsLayers::Store> HostedStore;
        if(Action=="Stop"||Action=="Unregister"||Action=="Start")
        {
            HostedStore=std::make_unique<NanaBox::HcsLayers::Store>();
            NanaBox::HostedSystems::Dependencies::Read(*HostedStore).RequireParentQuiescent(Id);
        }
        Store.Edit([&](Json& Data) {
            if(Action=="Unregister")
            {
                // ControlService acknowledges dispatch, not HandlerEx support.
                // Trust only a protected advertisement from this exact live
                // SCM process, under the same catalog lock as the queued edit.
                auto state=ServiceState(RegistrationGuard.get());
                auto capabilities=Data.value("ServiceCapabilities",Json::object());
                if(state.dwCurrentState!=SERVICE_RUNNING||state.dwProcessId!=capabilityPid||
                    ::WaitForSingleObject(capabilityProcess.get(),0)!=WAIT_TIMEOUT||
                    capabilities.value("Version",0)!=1||!capabilities.value("QueuedUnregisterV1",false)||
                    capabilities.value("ProcessId",0UL)!=capabilityPid||
                    capabilities.value("CreationTime",0ULL)!=capabilityCreation)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                        L"Upgrade the running runtime service before unregistering this VM.");
            }
            for (auto& Entry : Data["Machines"]) if (Entry.at("Id") == Id)
        {
            RequireNoPersistedDelegatedColdStart(Entry);
            Found = true;
            if(Action!="Unregister"&&Entry.value("PendingAction",std::string())=="Unregister")
                throw winrt::hresult_error(E_PENDING,L"Finish the pending VM unregistration before changing lifecycle policy or power state.");
            if(Action=="Unregister"&&(Entry.value("Phase",std::string())!="Stopped"||Entry.value("ProcessId",0UL)||
                !Entry.value("PendingAction",std::string()).empty()))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Stop this registered VM and finish pending actions before unregistering it.");
            if (Action == "Policy") Entry["Policy"] = NormalizePolicy(Request.at("Policy"));
            else { Entry["PendingAction"] = Action; Entry["RequestSequence"] = Entry.value("RequestSequence", 0ULL) + 1; }
            break;
        }});
        if (!Found) throw winrt::hresult_invalid_argument(L"Managed virtual machine was not found.");
        Wake(Store); return {{"Success", true}};
    }
    throw winrt::hresult_invalid_argument(L"Unknown runtime service operation.");
}

catch (...) { NanaBox::RuntimeErrors::Rethrow("ServiceAction", "dispatch"); }

bool NanaBox::RuntimeServiceSelfTest()
{
    try
    {
        for (auto Policy : {Json{{"StartAction", "invalid"}}, Json{{"StopAction", "invalid"}}, Json{{"StartDelaySeconds", -1}},
            Json{{"StopTimeoutSeconds", 0}}, Json{{"StopTimeoutSeconds", 601}}, Json{{"ForceOnTimeout", "true"}}})
        { bool Rejected = false; try { ValidatePolicy(Policy); } catch (...) { Rejected = true; } if (!Rejected) return false; }
        if (NanaBox::RuntimeVmMutexName("CaseSensitiveDisplay") != NanaBox::RuntimeVmMutexName("casesensitivedisplay")) return false;
        auto Policy = NormalizePolicy(Json::object());
        return Policy.at("StartAction") == "Nothing" && Policy.at("StopAction") == "Shutdown" && Policy.at("ForceOnTimeout") == false;
    }
    catch (...) { return false; }
}
