#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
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

    void RequireMissingService(SC_HANDLE manager, wchar_t const* name)
    {
        ScHandle existing;
        existing.value = OpenServiceW(manager, name, SERVICE_QUERY_STATUS);
        if (existing.value || GetLastError() == ERROR_SERVICE_MARKED_FOR_DELETE)
            throw Failure{L"A Guest Tool service is already registered. Use InstallWindowsGuest.ps1 from an administrator PowerShell 7 session to manage existing installations."};
        if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) Fail(L"Could not check the existing Guest Tool services");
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

    void Install(HINSTANCE module)
    {
        ScHandle manager, tool, network;
        manager.value = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
        if (!manager.value) Fail(L"Could not open Service Control Manager as an administrator");
        RequireMissingService(manager.value, toolName);
        RequireMissingService(manager.value, networkName);
        RequireMissingLegacyTask();
        auto const directory = InstallDirectory();
        auto const binary = directory + L"\\nanabox-guest-tool.exe";
        auto const uninstaller = directory + L"\\UninstallWindowsGuest.ps1";
        CreateInstallDirectory(directory);
        bool binaryCreated = false, uninstallCreated = false;
        try
        {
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
            L"Install the HCSBox Guest Tool and its network integration service on this Windows guest?\n\n"
            L"This installs only the default services; optional permissions remain disabled. "
            L"Use the PowerShell installer for upgrades and optional features.",
            title, MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return ERROR_CANCELLED;
        Install(module);
        MessageBoxW(nullptr, L"The HCSBox Guest Tool services are installed and running.", title, MB_OK | MB_ICONINFORMATION);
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
