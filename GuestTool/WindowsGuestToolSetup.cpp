#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <objbase.h>
#include <vector>
#include "WindowsGuestToolOwnedUpdate.h"
#include "WindowsGuestToolSetupResult.h"
#include "WindowsGuestToolRegistrationProbe.h"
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
        return NanaBox::GuestToolSetup::RemoveCreatedServiceAfterStop(
            [&]{ControlService(service.value,SERVICE_CONTROL_STOP,&status);},
            [&]{return WaitForService(service.value,SERVICE_STOPPED);},
            [&]{return DeleteService(service.value)!=FALSE;});
    }

    NanaBox::GuestToolSetup::ServiceState ReadServiceState(SC_HANDLE manager,bool network)
    {
        using State=NanaBox::GuestToolSetup::ServiceState;
        if(!manager)return State::Unavailable;
        ScHandle service;
        service.value=OpenServiceW(manager,network?networkName:toolName,SERVICE_QUERY_STATUS);
        SERVICE_STATUS_PROCESS state{};
        DWORD needed{};
        if(!service.value||!QueryServiceStatusEx(service.value,SC_STATUS_PROCESS_INFO,
            reinterpret_cast<BYTE*>(&state),static_cast<DWORD>(sizeof(state)),&needed))
            return State::Unavailable;
        if(state.dwCurrentState==SERVICE_RUNNING&&state.dwProcessId!=0)return State::Running;
        if(state.dwCurrentState==SERVICE_STOPPED)return State::Stopped;
        return State::Transitioning;
    }

    bool Install(HINSTANCE module,NanaBox::GuestToolSetup::SetupIntent intent,
        NanaBox::GuestToolSetup::ExpectedServiceState& expected)
    {
        using namespace NanaBox::GuestToolOwnedUpdate;
        std::array<bool,2> priorRunning{};
        if(TryUpgradeExisting([&](PayloadSlot slot,std::wstring const& target)
        {
            bool created=false;
            WritePayload(module,slot==PayloadSlot::Core?101:102,target,created);
        },intent,&priorRunning))
        {
            expected={priorRunning[1],priorRunning[0]}; // Update transaction orders network before core.
            return true;
        }

        ScHandle manager, tool, network;
        manager.value = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
        if (!manager.value) Fail(L"Could not open Service Control Manager as an administrator");

        auto const directory = InstallDirectory();
        auto const binary = directory + L"\\nanabox-guest-tool.exe";
        auto const uninstaller = directory + L"\\UninstallWindowsGuest.ps1";

        CreateInstallDirectory(directory);
        bool binaryCreated = false, uninstallCreated = false;
        FileHandle lock;
        try
        {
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
            // Keep the same exclusive setup lock through rollback. If
            // acquiring it failed, do not touch files without ownership.
            bool clean = lock.value!=INVALID_HANDLE_VALUE;
            if (clean)
            {
                clean = RemoveCreatedService(tool);
                clean = RemoveCreatedService(network) && clean;
                if (clean)
                {
                    if (uninstallCreated) clean = DeleteFileW(uninstaller.c_str()) && clean;
                    if (binaryCreated) clean = DeleteFileW(binary.c_str()) && clean;
                    if (clean)
                    {
                        CloseHandle(lock.value);lock.value=INVALID_HANDLE_VALUE;
                        clean = RemoveDirectoryW(directory.c_str()) != FALSE;
                    }
                }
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
    using namespace NanaBox::GuestToolSetup;
    const auto mode = ParseSetupMode(commandLine ? std::wstring_view{commandLine} : std::wstring_view{});
    const bool interactive = mode != SetupMode::Quiet;
    try
    {
        if (mode == SetupMode::Invalid) return ERROR_INVALID_PARAMETER;
        if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
            Fail(L"Could not restrict setup DLL loading to Windows system directories");
        RequireNativeArchitecture();
        auto intent=SetupIntent::Automatic;
        if (interactive)
        {
            auto evidence=ServiceAcl::Unverified;
            std::string_view const current=InspectDefaultRegistrationPair(false,evidence);
            intent=ReviewRegistration(current);
            if (intent==SetupIntent::Refuse) throw Failure{SetupReviewRefusal(current)};
            auto const prompt=intent==SetupIntent::Install ? InstallConfirmation : UpdateConfirmation;
            if (MessageBoxW(nullptr,prompt,title,MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDOK)
                return ERROR_CANCELLED;
        }
        ExpectedServiceState expected;
        const auto updated=Install(module,intent,expected);
        // The transaction has committed. A status-read failure is not an
        // install failure and must not trigger rollback or encourage a retry.
        try
        {
            ScHandle manager;
            manager.value=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
            const auto result=NanaBox::GuestToolSetup::ReadCompletion(updated,expected,
                [&](bool network){return ReadServiceState(manager.value,network);});
            if (interactive)
                MessageBoxW(nullptr,result.Text.c_str(),title,
                    MB_OK|(result.Warning?MB_ICONWARNING:MB_ICONINFORMATION));
            return CompletionExitCode(mode, result.Warning);
        }
        catch (...)
        {
            if (interactive)
                MessageBoxW(nullptr,L"Setup completed, but service status could not be verified. Check Services before retrying setup.",
                    title,MB_OK|MB_ICONWARNING);
            return CompletionExitCode(mode, true);
        }
    }
    catch (Failure const& error)
    {
        if (interactive)
            MessageBoxW(nullptr, error.text.c_str(), title, MB_OK | MB_ICONERROR);
    }
    catch (...)
    {
        if (interactive)
            MessageBoxW(nullptr, L"Setup failed. No successful installation is being reported.", title, MB_OK | MB_ICONERROR);
    }
    return 1;
}
