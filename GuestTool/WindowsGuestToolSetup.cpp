#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <objbase.h>
#include <vector>
#include "WindowsGuestToolSetupUpgrade.h"
#include <shlobj.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <new>
#include <string>

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t title[] = L"HCSBox Guest Tool Setup";
    constexpr wchar_t toolName[] = L"NanaBoxGuestTool";
    constexpr wchar_t networkName[] = L"NanaBoxGuestNetwork";

    struct Failure { std::wstring text; };
    [[noreturn]] void Fail(wchar_t const* what, DWORD error = GetLastError())
    { throw Failure{std::wstring(what) + L" (code " + std::to_wstring(error) + L")."}; }

    struct ScHandle
    {
        SC_HANDLE value{};
        ~ScHandle() { if (value) CloseServiceHandle(value); }
        ScHandle() = default;
        ScHandle(ScHandle const&) = delete;
        ScHandle& operator=(ScHandle const&) = delete;
    };

    // Check the native guest architecture before writing or registering services.
    void RequireNativeArchitecture()
    {
        using Query = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
        auto const query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
        USHORT processMachine{}, nativeMachine{};
        if (!query || !query(GetCurrentProcess(), &processMachine, &nativeMachine))
            throw Failure{L"Setup could not determine the Windows guest architecture. Use the matching package and CLI installer."};
#if defined(_M_ARM64)
        constexpr USHORT expected = IMAGE_FILE_MACHINE_ARM64;
#elif defined(_M_X64)
        constexpr USHORT expected = IMAGE_FILE_MACHINE_AMD64;
#else
#error Unsupported Guest Tool setup architecture
#endif
        if (processMachine != IMAGE_FILE_MACHINE_UNKNOWN || nativeMachine != expected)
            throw Failure{L"This setup does not match the native Windows guest architecture. Use the matching Guest Tool package."};
    }

    bool OpenOwnedCandidate(ScHandle& service, SC_HANDLE manager, wchar_t const* name)
    {
        service.value=OpenServiceW(manager,name,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_START|SERVICE_STOP|READ_CONTROL);
        if(service.value)return true;
        const auto error=GetLastError();
        if(error==ERROR_SERVICE_DOES_NOT_EXIST)return false;
        Fail(L"Could not inspect the existing Guest Tool service",error);
    }

    void RequireMissingLegacyTask()
    {
        auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(hr)) Fail(L"Could not initialize the legacy-installation check", static_cast<DWORD>(hr));
        struct Uninitialize { ~Uninitialize() { CoUninitialize(); } } uninitialize;
        ComPtr<ITaskService> tasks;
        hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(tasks.GetAddressOf()));
        if (FAILED(hr)) Fail(L"Could not open Task Scheduler", static_cast<DWORD>(hr));
        VARIANT empty{};
        hr = tasks->Connect(empty, empty, empty, empty);
        if (FAILED(hr)) Fail(L"Could not connect to Task Scheduler", static_cast<DWORD>(hr));
        struct String
        {
            BSTR value;
            explicit String(wchar_t const* s) : value(SysAllocString(s)) { if (!value) throw std::bad_alloc(); }
            ~String() { SysFreeString(value); }
        };
        ComPtr<ITaskFolder> root;
        hr = tasks->GetFolder(String(L"\\").value, root.GetAddressOf());
        if (FAILED(hr)) Fail(L"Could not check for an older Guest Tool installation", static_cast<DWORD>(hr));
        ComPtr<IRegisteredTask> task;
        hr = root->GetTask(String(L"NanaBox Guest Network Service").value, task.GetAddressOf());
        if (SUCCEEDED(hr))
            throw Failure{L"An older Guest Tool task is still registered. Use InstallWindowsGuest.ps1 from an administrator PowerShell 7 session to upgrade it."};
        if (hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            Fail(L"Could not verify that the older Guest Tool task is absent", static_cast<DWORD>(hr));
    }

    std::wstring InstallDirectory()
    {
        PWSTR raw{};
        auto hr = SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT_PATH, nullptr, &raw);
        if (FAILED(hr)) Fail(L"Could not resolve Program Files", static_cast<DWORD>(hr));
        struct FreePath { PWSTR value; ~FreePath() { CoTaskMemFree(value); } } path{raw};
        return std::wstring(path.value) + L"\\NanaBox GuestTool";
    }

    void CreateInstallDirectory(std::wstring const& path)
    {
        PSECURITY_DESCRIPTOR raw{};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &raw, nullptr))
            Fail(L"Could not construct the protected installation permissions");
        struct FreeDescriptor { PSECURITY_DESCRIPTOR value; ~FreeDescriptor() { LocalFree(value); } } free{raw};
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), raw, FALSE};
        if (!CreateDirectoryW(path.c_str(), &attributes))
        {
            auto const error = GetLastError();
            if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
                throw Failure{L"The Guest Tool installation folder already exists. Use the administrator CLI to review or upgrade it; setup did not overwrite it."};
            Fail(L"Could not create the protected installation directory", error);
        }
    }

    void WritePayload(HINSTANCE module, WORD id, std::wstring const& path, bool& created)
    {
        auto const resource = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        if (!resource) Fail(L"An embedded setup file is missing");
        DWORD const size = SizeofResource(module, resource);
        auto const loaded = LoadResource(module, resource);
        auto const bytes = loaded ? LockResource(loaded) : nullptr;
        if (!bytes || !size) Fail(L"An embedded setup file is invalid", ERROR_RESOURCE_DATA_NOT_FOUND);
        auto const file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) Fail(L"Could not create a protected setup file");
        created = true;
        DWORD written{};
        bool const ok = WriteFile(file, bytes, size, &written, nullptr) != FALSE;
        DWORD const error = ok ? ERROR_WRITE_FAULT : GetLastError();
        CloseHandle(file);
        if (!ok || written != size) Fail(L"Could not write the embedded setup file", error);
    }

    void ValidatePayload(std::wstring const& executable, std::wstring const& directory)
    {
        std::wstring command = L"\"" + executable + L"\" --self-test";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, directory.c_str(), &startup, &process))
            Fail(L"Could not start the embedded Guest Tool self-test");
        CloseHandle(process.hThread);
        auto const wait = WaitForSingleObject(process.hProcess, 30'000);
        DWORD result{};
        bool const success = wait == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &result) && result == 0;
        if (wait != WAIT_OBJECT_0)
        {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5'000);
        }
        CloseHandle(process.hProcess);
        if (!success) throw Failure{L"The embedded Guest Tool self-test did not pass."};
    }

    void Register(ScHandle& service, SC_HANDLE manager, wchar_t const* name, wchar_t const* label, std::wstring const& command)
    {
        service.value = CreateServiceW(manager, name, label,
            SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP | DELETE,
            SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(),
            nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!service.value) Fail(L"Could not register a Guest Tool service");
        SC_ACTION actions[] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 30000}};
        SERVICE_FAILURE_ACTIONSW recovery{};
        recovery.dwResetPeriod = 86400;
        recovery.cActions = static_cast<DWORD>(sizeof(actions) / sizeof(actions[0]));
        recovery.lpsaActions = actions;
        if (!ChangeServiceConfig2W(service.value, SERVICE_CONFIG_FAILURE_ACTIONS, &recovery))
            Fail(L"Could not configure Guest Tool service recovery");
    }

    bool WaitForService(SC_HANDLE service, DWORD desired)
    {
        auto const start = GetTickCount64();
        do
        {
            SERVICE_STATUS status{};
            if (!QueryServiceStatus(service, &status)) return false;
            if (status.dwCurrentState == desired) return true;
            if (desired == SERVICE_RUNNING && status.dwCurrentState == SERVICE_STOPPED) return false;
            Sleep(100);
        } while (GetTickCount64() - start < 30'000);
        return false;
    }

    void Start(ScHandle const& service)
    {
        if (!StartServiceW(service.value, 0, nullptr)) Fail(L"Could not start a Guest Tool service");
        if (!WaitForService(service.value, SERVICE_RUNNING))
            throw Failure{L"A Guest Tool service did not reach the Running state."};
    }

    bool RemoveCreatedService(ScHandle const& service)
    {
        if (!service.value) return true;
        SERVICE_STATUS status{};
        ControlService(service.value, SERVICE_CONTROL_STOP, &status);
        bool const stopped = WaitForService(service.value, SERVICE_STOPPED);
        bool const deleted = DeleteService(service.value) != FALSE;
        return stopped && deleted;
    }

    struct FileHandle
    {
        HANDLE value=INVALID_HANDLE_VALUE;
        ~FileHandle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    };

    void LockNativeSetup(FileHandle& lock,std::wstring const& directory)
    {
        auto const path=directory+L"\\.native-setup-lock";
        lock.value=CreateFileW(path.c_str(),DELETE,0,nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(lock.value==INVALID_HANDLE_VALUE)Fail(L"Could not exclusively lock the Guest Tool installation");
    }

    // A default GUI installation has only SYSTEM and Administrators write
    // authority. Reject customized ACLs rather than adopting or resetting them.
    void CheckProtectedFile(HANDLE file,bool directory)
    {
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(file,&info))Fail(L"Could not inspect Guest Tool file identity");
        if((info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||
            static_cast<bool>(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=directory||
            (!directory&&info.nNumberOfLinks!=1))
            throw Failure{L"Setup found a linked or unexpected Guest Tool path. Nothing was overwritten."};
        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR raw=nullptr;
        const auto error=GetSecurityInfo(file,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,nullptr,&acl,nullptr,&raw);
        struct Free{PSECURITY_DESCRIPTOR value;~Free(){if(value)LocalFree(value);}} hold{raw};
        auto trusted=[](PSID sid){return IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinBuiltinAdministratorsSid);};
        SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision{};
        if(error||!owner||!trusted(owner)||!acl||acl->AceCount!=2||
            !GetSecurityDescriptorControl(raw,&control,&revision)||(directory&&!(control&SE_DACL_PROTECTED)))
            throw Failure{L"Setup cannot establish ownership of the existing Guest Tool files. Use the administrator CLI to inspect them."};
        bool system=false,admins=false;
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            PVOID entry{};
            if(!GetAce(acl,i,&entry))Fail(L"Could not inspect the Guest Tool ACL");
            const auto* ace=static_cast<ACCESS_ALLOWED_ACE const*>(entry);
            if(ace->Header.AceType!=ACCESS_ALLOWED_ACE_TYPE||
                (ace->Header.AceFlags&INHERIT_ONLY_ACE)||ace->Mask!=FILE_ALL_ACCESS)
                throw Failure{L"Setup does not modify a customized Guest Tool ACL."};
            auto sid=const_cast<DWORD*>(&ace->SidStart);
            system=system||!!IsWellKnownSid(sid,WinLocalSystemSid);
            admins=admins||!!IsWellKnownSid(sid,WinBuiltinAdministratorsSid);
        }
        if(!system||!admins)throw Failure{L"Setup does not modify a customized Guest Tool ACL."};
    }

    void OpenCheckedPath(FileHandle& result,std::wstring const& path,bool directory,bool checkAcl)
    {
        result.value=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES|(checkAcl?READ_CONTROL:0),
            FILE_SHARE_READ|FILE_SHARE_WRITE|(directory?0:FILE_SHARE_DELETE),nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr);
        if(result.value==INVALID_HANDLE_VALUE)Fail(L"Could not open the existing Guest Tool path");
        if(checkAcl)CheckProtectedFile(result.value,directory);
        else
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if(!GetFileInformationByHandle(result.value,&info)||
               !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                throw Failure{L"The Program Files path is not an ordinary directory."};
        }
    }

    void RequireExactService(ScHandle const& service,std::wstring const& command)
    {
        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR raw=nullptr;
        const auto error=GetSecurityInfo(service.value,SE_SERVICE,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,nullptr,&acl,nullptr,&raw);
        struct Free{PSECURITY_DESCRIPTOR value;~Free(){if(value)LocalFree(value);}} hold{raw};
        auto trusted=[](PSID sid){return sid&&(IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinBuiltinAdministratorsSid));};
        if(error||!trusted(owner)||!acl)
            throw Failure{L"Could not establish ownership of the existing Guest Tool service."};
        constexpr DWORD mutation=SERVICE_CHANGE_CONFIG|WRITE_DAC|WRITE_OWNER|DELETE|GENERIC_WRITE|GENERIC_ALL;
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            PVOID entry{};
            if(!GetAce(acl,i,&entry))Fail(L"Could not inspect the Guest Tool service ACL");
            const auto* header=static_cast<ACE_HEADER const*>(entry);
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)
                throw Failure{L"The Guest Tool service uses a nonstandard access policy."};
            const auto* ace=static_cast<ACCESS_ALLOWED_ACE const*>(entry);
            if((ace->Mask&mutation)&&!trusted(const_cast<DWORD*>(&ace->SidStart)))
                throw Failure{L"Setup will not update a Guest Tool service that another account can reconfigure."};
        }
        DWORD bytes=0;QueryServiceConfigW(service.value,nullptr,0,&bytes);
        if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||!bytes||bytes>65536)
            Fail(L"Could not size the existing Guest Tool registration");
        std::vector<BYTE> buffer(bytes);
        auto* config=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
        if(!QueryServiceConfigW(service.value,config,bytes,&bytes))Fail(L"Could not read the existing Guest Tool registration");
        if(config->dwServiceType!=SERVICE_WIN32_OWN_PROCESS||!config->lpBinaryPathName||
            command!=config->lpBinaryPathName||!config->lpServiceStartName||
            _wcsicmp(config->lpServiceStartName,L"LocalSystem")||
            (config->lpDependencies&&*config->lpDependencies))
            throw Failure{L"GUI update supports only the exact default Guest Tool registrations. Use the administrator CLI for customized installations."};
    }

    DWORD ServiceState(ScHandle const& service)
    {
        SERVICE_STATUS status{};
        if(!QueryServiceStatus(service.value,&status))Fail(L"Could not query Guest Tool service state");
        return status.dwCurrentState;
    }

    void StopExisting(ScHandle const& service)
    {
        auto const state=ServiceState(service);
        if(state==SERVICE_STOPPED)return;
        SERVICE_STATUS result{};
        if(state!=SERVICE_STOP_PENDING&&!ControlService(service.value,SERVICE_CONTROL_STOP,&result)&&
            GetLastError()!=ERROR_SERVICE_NOT_ACTIVE)Fail(L"Could not stop the existing Guest Tool service");
        if(!WaitForService(service.value,SERVICE_STOPPED))
            throw Failure{L"An existing Guest Tool service did not stop."};
    }

    void Upgrade(HINSTANCE module,ScHandle const& tool,ScHandle const& network,
        std::wstring const& directory,std::wstring const& binary,std::wstring const& uninstaller)
    {
        auto const parent=directory.substr(0,directory.find_last_of(L'\\'));
        // Supported Program Files is a normal direct child of the drive root.
        // Decline custom indirection instead of resolving through linked ancestors.
        if(parent.size()<4||parent[1]!=L':'||parent[2]!=L'\\'||parent.find(L'\\',3)!=parent.npos)
            throw Failure{L"Use the administrator CLI for a custom Program Files path."};
        FileHandle programFiles,install;
        OpenCheckedPath(programFiles,parent,true,false);
        OpenCheckedPath(install,directory,true,true);
        FileHandle lock;
        LockNativeSetup(lock,directory);
        const auto command=L"\""+binary+L"\" --service";
        RequireExactService(tool,command);
        RequireExactService(network,command+L" --network");
        {
            FileHandle executable,script;
            OpenCheckedPath(executable,binary,false,true);
            OpenCheckedPath(script,uninstaller,false,true);
        }
        ScHandle const* services[]{&network,&tool};
        std::array<bool,2> running{};
        for(unsigned i=0;i<2;++i)
        {
            const auto state=ServiceState(*services[i]);
            if(state!=SERVICE_RUNNING&&state!=SERVICE_STOPPED)
                throw Failure{L"Wait for both Guest Tool services to settle before updating."};
            running[i]=state==SERVICE_RUNNING;
        }

        GUID stageId{};
        if(FAILED(CoCreateGuid(&stageId)))Fail(L"Could not create a protected update identity",ERROR_GEN_FAILURE);
        wchar_t identity[40]{};
        if(!StringFromGUID2(stageId,identity,40))Fail(L"Could not encode the update identity",ERROR_GEN_FAILURE);
        auto const work=directory+L"\\.update-"+identity;
        const std::array<std::wstring,2> targets{binary,uninstaller};
        const std::array<std::wstring,2> staged{work+L"\\new.exe",work+L"\\new.ps1"};
        const std::array<std::wstring,2> past{work+L"\\previous.exe",work+L"\\previous.ps1"};
        CreateInstallDirectory(work);
        bool recoveryFailed=false;
        std::array<bool,2> touched{};
        auto clean=[&]{
            if(recoveryFailed)return;
            for(unsigned i=0;i<2;++i){DeleteFileW(staged[i].c_str());DeleteFileW(past[i].c_str());}
            RemoveDirectoryW(work.c_str());
        };
        try
        {
            for(unsigned i=0;i<2;++i)
            {
                bool created=false;
                WritePayload(module,static_cast<WORD>(101+i),staged[i],created);
                if(!CopyFileW(targets[i].c_str(),past[i].c_str(),TRUE))Fail(L"Could not save the prior Guest Tool file");
            }
            ValidatePayload(staged[0],work);
            // Check SCM identity again after staging and before stopping either service.
            RequireExactService(tool,command);
            RequireExactService(network,command+L" --network");
            for(unsigned i=0;i<2;++i)
            {
                const auto expectedState = static_cast<DWORD>(running[i] ? SERVICE_RUNNING : SERVICE_STOPPED);
                if (ServiceState(*services[i]) != expectedState)
                    throw Failure{L"Guest Tool service state changed during update preparation. Retry when it is stable."};
            }
            NanaBox::GuestToolSetup::UpgradeOwnedPair(running,
                [&](unsigned i){StopExisting(*services[i]);},
                [&](unsigned i){
                    touched[i]=true;
                    if(!ReplaceFileW(targets[i].c_str(),staged[i].c_str(),nullptr,0,nullptr,nullptr))
                        Fail(L"Could not atomically replace the Guest Tool file");
                },
                [&](unsigned i){
                    if(!touched[i])return;
                    if(!MoveFileExW(past[i].c_str(),targets[i].c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                        Fail(L"Could not restore a previous Guest Tool file");
                },
                [&](unsigned i){if(ServiceState(*services[i])!=SERVICE_RUNNING)Start(*services[i]);},
                [&]{recoveryFailed=true;});
        }
        catch(...)
        {
            clean();
            if(recoveryFailed)throw Failure{L"Guest Tool update failed. Recovery files were retained at: "+work};
            throw;
        }
        clean();
    }

    bool Install(HINSTANCE module)
    {
        ScHandle manager, tool, network;
        manager.value = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
        if (!manager.value) Fail(L"Could not open Service Control Manager as an administrator");
        const auto toolExists=OpenOwnedCandidate(tool,manager.value,toolName);
        const auto networkExists=OpenOwnedCandidate(network,manager.value,networkName);
        if(toolExists!=networkExists)
            throw Failure{L"A partial Guest Tool setup is present. Use the administrator CLI to inspect it."};
        RequireMissingLegacyTask();
        auto const directory = InstallDirectory();
        auto const binary = directory + L"\\nanabox-guest-tool.exe";
        auto const uninstaller = directory + L"\\UninstallWindowsGuest.ps1";
        if(toolExists){Upgrade(module,tool,network,directory,binary,uninstaller);return true;}
        CreateInstallDirectory(directory);
        bool binaryCreated = false, uninstallCreated = false;
        try
        {
            FileHandle lock;
            LockNativeSetup(lock,directory);
            WritePayload(module, 101, binary, binaryCreated);
            WritePayload(module, 102, uninstaller, uninstallCreated);
            ValidatePayload(binary, directory);
            auto const command = L"\"" + binary + L"\" --service";
            Register(tool, manager.value, toolName, L"NanaBox GuestTool", command);
            Register(network, manager.value, networkName, L"NanaBox Guest Network", command + L" --network");
            Start(network);
            Start(tool);
        }
        catch (...)
        {
            bool clean = RemoveCreatedService(tool);
            clean = RemoveCreatedService(network) && clean;
            if (clean)
            {
                if (uninstallCreated) clean = DeleteFileW(uninstaller.c_str()) && clean;
                if (binaryCreated) clean = DeleteFileW(binary.c_str()) && clean;
                clean = RemoveDirectoryW(directory.c_str()) && clean;
            }
            if (!clean)
                throw Failure{L"Setup failed and could not fully roll back its changes. Use the administrator CLI to inspect the Guest Tool installation before retrying."};
            throw;
        }
        return false;
    }
}

int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR commandLine, int)
{
    try
    {
        if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
            Fail(L"Could not restrict setup DLL loading to Windows system directories");
        if (commandLine && *commandLine)
            throw Failure{L"This setup has no command-line options. Use InstallWindowsGuest.ps1 for unattended installation or optional features."};
        RequireNativeArchitecture();
        if (MessageBoxW(nullptr,
            L"Install or update the HCSBox Guest Tool on this Windows guest?\n\n"
            L"New installations use default permissions. An update preserves existing service settings and running state. "
            L"Use the administrator CLI for legacy or customized installations and optional features.",
            title, MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return ERROR_CANCELLED;
        const auto updated=Install(module);
        MessageBoxW(nullptr, updated?L"The HCSBox Guest Tool was updated; existing settings and service states were preserved."
            :L"The HCSBox Guest Tool services are installed and running.", title, MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    catch (Failure const& error)
    {
        MessageBoxW(nullptr, error.text.c_str(), title, MB_OK | MB_ICONERROR);
    }
    catch (...)
    {
        MessageBoxW(nullptr, L"Setup failed. No successful installation is being reported.", title, MB_OK | MB_ICONERROR);
    }
    return 1;
}
