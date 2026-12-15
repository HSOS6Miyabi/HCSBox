#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <objbase.h>
#include <vector>
#include "WindowsGuestToolOwnedUpdate.h"
#include <shlobj.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <new>
#include <string>

using Microsoft::WRL::ComPtr;

namespace
{
    using namespace NanaBox::GuestToolOwnedUpdate::Detail;
    constexpr wchar_t title[] = L"HCSBox Guest Tool Setup";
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

    bool RemoveCreatedService(ScHandle const& service)
    {
        if (!service.value) return true;
        SERVICE_STATUS status{};
        ControlService(service.value, SERVICE_CONTROL_STOP, &status);
        bool const stopped = WaitForService(service.value, SERVICE_STOPPED);
        bool const deleted = DeleteService(service.value) != FALSE;
        return stopped && deleted;
    }

    bool Install(HINSTANCE module)
    {
        using namespace NanaBox::GuestToolOwnedUpdate;
        if(TryUpgradeExisting([&](PayloadSlot slot,std::wstring const& target)
        {
            bool created=false;
            WritePayload(module,slot==PayloadSlot::Core?101:102,target,created);
        }))return true;

        ScHandle manager, tool, network;
        manager.value = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
        if (!manager.value) Fail(L"Could not open Service Control Manager as an administrator");

        auto const directory = InstallDirectory();
        auto const binary = directory + L"\\nanabox-guest-tool.exe";
        auto const uninstaller = directory + L"\\UninstallWindowsGuest.ps1";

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
