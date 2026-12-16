#include "pch.h"
#include "SerialRelayPowerPolicy.h"
#include "RuntimeBuildIdentity.h"
#include "LocalizedText.h"

#include "MainWindow.h"
#include <filesystem>
#include <mutex>
#include "ExitConfirmationPage.h"

#include <Mile.Xaml.h>

#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>

#include <ShlObj.h>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include "Utils.h"
#include "NetworkReconciliation.h"
#include "PowerTransition.h"
#include "ConsoleReconnectPolicy.h"
#include "Plan9Reconciliation.h"
#include "KeyboardText.h"
#include "ScsiTopology.h"
#include "ScsiReconciliation.h"
#include "NativeCheckpointManagerView.h"
#include "NativeCheckpointListing.h"
#include "CheckpointArtifactNative.h"
#include "RuntimeControl.h"
#include "RuntimeService.h"
#include "RuntimeStorageTrust.h"
#include "RuntimeErrorDetail.h"
#include "WorkspaceHistory.h"

#include <map>
#include <optional>
#include <thread>
#include <commctrl.h>
#pragma comment(lib, "Comctl32.lib")

#include "NanaBoxResources.h"

#include "VmmsCertificate.h"

namespace winrt
{
    using Windows::UI::Core::CoreDispatcherPriority;
    using Windows::ApplicationModel::DataTransfer::Clipboard;
    using Windows::ApplicationModel::DataTransfer::DataPackage;
    using Windows::Storage::Streams::RandomAccessStreamReference;
    using Windows::UI::Xaml::Hosting::DesktopWindowXamlSource;
}

namespace
{
    winrt::hstring ConsoleUiText(wchar_t const* key, wchar_t const* english, wchar_t const* chinese)
    {
        auto fallback = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
        auto resource = std::wstring(L"MainWindow/") + key;
        auto text = ::NanaBox::GetAppLocalizedString(resource.c_str(), fallback);
        return text.empty() || std::wstring_view(text.c_str()) == std::wstring_view(resource) ? winrt::hstring(fallback) : text;
    }

    std::wstring DisplayZoomPreferencesPath()
    {
        return ::GetLocalStateFolderPath() + L"\\ConsoleDisplayPreferences.json";
    }

    nlohmann::json ReadDisplayZoomPreferences()
    {
        auto Path = DisplayZoomPreferencesPath();
        if (::GetFileAttributesW(Path.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            auto Error = ::GetLastError();
            if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
                return nlohmann::json::object();
            winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
        }
        auto Result = nlohmann::json::parse(::ReadAllTextFromUtf8TextFile(Path));
        if (!Result.is_object()) throw winrt::hresult_invalid_argument();
        return Result;
    }

    std::optional<unsigned> ReadDisplayZoom(std::wstring const& Configuration)
    {
        auto Data = ReadDisplayZoomPreferences();
        for (auto Entry = Data.begin(); Entry != Data.end(); ++Entry)
        {
            if (!NanaBox::WorkspaceHistory::SamePath(Mile::ToWideString(CP_UTF8, Entry.key()), Configuration)) continue;
            auto Value = Entry.value().is_object() ? Entry.value().at("Percentage") : Entry.value();
            if (!Value.is_number_integer()) throw winrt::hresult_invalid_argument();
            auto Percentage = Value.get<int>();
            if (Percentage < 25 || Percentage > 400) throw winrt::hresult_invalid_argument();
            return static_cast<unsigned>(Percentage);
        }
        return {};
    }

    bool ReadManualDisplayZoom(std::wstring const& Configuration)
    {
        auto Data = ReadDisplayZoomPreferences();
        for (auto Entry = Data.begin(); Entry != Data.end(); ++Entry)
            if (NanaBox::WorkspaceHistory::SamePath(Mile::ToWideString(CP_UTF8, Entry.key()), Configuration))
                return Entry.value().is_object() ? Entry.value().value("ManualDisplayZoom", true) : true;
        return false;
    }

    NanaBox::DisplayMode ReadClassicDisplayMode(std::wstring const& Configuration)
    {
        auto Data = ReadDisplayZoomPreferences();
        for (auto Entry = Data.begin(); Entry != Data.end(); ++Entry)
        {
            if (!NanaBox::WorkspaceHistory::SamePath(Mile::ToWideString(CP_UTF8, Entry.key()), Configuration)) continue;
            // Legacy numeric zoom preferences mean manual presentation.
            if (!Entry.value().is_object()) return NanaBox::DisplayMode::Manual;
            auto Mode = Entry.value().value("Mode", std::string("Manual"));
            if (Mode == "Manual") return NanaBox::DisplayMode::Manual;
            if (Mode == "AutoFit") return NanaBox::DisplayMode::AutoFit;
            if (Mode == "AutoResolution") return NanaBox::DisplayMode::AutoResolution;
            throw winrt::hresult_invalid_argument();
        }
        return NanaBox::DisplayMode::Manual;
    }

    bool ReadClassicResolutionRetry(std::wstring const& Configuration)
    {
        auto Data = ReadDisplayZoomPreferences();
        for (auto Entry = Data.begin(); Entry != Data.end(); ++Entry)
            if (NanaBox::WorkspaceHistory::SamePath(Mile::ToWideString(CP_UTF8, Entry.key()), Configuration))
                return Entry.value().is_object() && Entry.value().value("ClassicResolutionNeedsRetry", false);
        return false;
    }

    void WriteDisplayZoom(std::wstring const& Configuration, unsigned Percentage, NanaBox::DisplayMode Mode,
        bool ManualDisplayZoom, bool WriteZoom, std::optional<bool> ClassicResolutionNeedsRetry)
    {
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, L"Local\\NanaBox.ConsoleDisplayPreferences"));
        winrt::check_pointer(Mutex.get());
        auto Wait = ::WaitForSingleObject(Mutex.get(), 2000);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED)
            winrt::throw_hresult(HRESULT_FROM_WIN32(Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ::GetLastError()));
        auto Unlock = Mile::ScopeExitTaskHandler([&]() { ::ReleaseMutex(Mutex.get()); });
        // Read while holding the preference lock and replace atomically through
        // the existing writer, preserving preferences for every other VM.
        auto Data = ReadDisplayZoomPreferences();
        auto Key = Mile::ToString(CP_UTF8, Configuration);
        for (auto Entry = Data.begin(); Entry != Data.end(); ++Entry)
            if (NanaBox::WorkspaceHistory::SamePath(Mile::ToWideString(CP_UTF8, Entry.key()), Configuration))
            {
                Key = Entry.key();
                break;
            }
        auto& Entry = Data[Key];
        if (WriteZoom || !Entry.is_object())
        {
            if (!Entry.is_object()) Entry = nlohmann::json::object();
            Entry["Percentage"] = Percentage;
            Entry["ManualDisplayZoom"] = ManualDisplayZoom;
            Entry["Mode"] = Mode == NanaBox::DisplayMode::AutoFit ? "AutoFit" :
                Mode == NanaBox::DisplayMode::AutoResolution ? "AutoResolution" : "Manual";
        }
        if (ClassicResolutionNeedsRetry)
            Entry["ClassicResolutionNeedsRetry"] = *ClassicResolutionNeedsRetry;
        ::WriteAllTextToUtf8TextFile(DisplayZoomPreferencesPath(), Data.dump(2));
    }

    void RecordConsoleEvent(WORD type, std::wstring const& text) noexcept
    {
        if (HANDLE source = ::RegisterEventSourceW(nullptr, L"NanaBox"))
        {
            LPCWSTR strings[] = {text.c_str()};
            ::ReportEventW(source, type, 0, type == EVENTLOG_INFORMATION_TYPE ? 1001 : 1002,
                nullptr, 1, 0, strings, nullptr);
            ::DeregisterEventSource(source);
        }
    }
    struct CheckpointWindowLifetime
    {
        winrt::handle Ready{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        winrt::handle Destroyed{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        winrt::hresult CloseFailure{S_OK};
        bool Closed = false;
        static LRESULT CALLBACK Subclass(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam,
            UINT_PTR Id, DWORD_PTR Data)
        {
            auto State = reinterpret_cast<CheckpointWindowLifetime*>(Data);
            if (Message == WM_DESTROY)
            {
                // This modeless island shares the console UI thread. Mile.Xaml
                // 2.5.1616's default WM_DESTROY also posts thread-wide WM_QUIT.
                // Perform its island cleanup here without generating a quit.
                // The property owns the reference detached by Mile's WM_CREATE;
                // remove it before Close so reentrant teardown cannot reuse it.
                ::RemovePropW(Window, L"BackgroundFallbackColor");
                winrt::Windows::UI::Xaml::Hosting::DesktopWindowXamlSource Source{nullptr};
                winrt::attach_abi(Source, ::RemovePropW(Window, L"XamlWindowSource"));
                if (Source)
                {
                    try { Source.Close(); }
                    catch (...) { State->CloseFailure = winrt::to_hresult(); }
                }
                return 0;
            }
            if (Message == WM_GETMINMAXINFO)
            {
                auto Limits = reinterpret_cast<MINMAXINFO*>(LParam);
                const auto Dpi = ::GetDpiForWindow(Window);
                Limits->ptMinTrackSize.x = ::MulDiv(480, Dpi, USER_DEFAULT_SCREEN_DPI);
                Limits->ptMinTrackSize.y = ::MulDiv(360, Dpi, USER_DEFAULT_SCREEN_DPI);
                return 0;
            }
            if (Message == WM_NCDESTROY)
            {
                State->Closed = true;
                ::SetEvent(State->Ready.get());
                ::RemoveWindowSubclass(Window, Subclass, Id);
                const auto Result = ::DefSubclassProc(Window, Message, WParam, LParam);
                ::SetEvent(State->Destroyed.get());
                return Result;
            }
            return ::DefSubclassProc(Window, Message, WParam, LParam);
        }
    };

    winrt::Windows::Foundation::IAsyncAction ShowCheckpointWindow(HWND window,
        NanaBox::NativeCheckpointViewOperations operations,
        std::function<void(HWND)> testHostReady = {})
    {
            // The connection window's XAML island is only the toolbar height.
            // Its popup layer cannot host a checkpoint manager. Use an owned,
            // modeless top-level island, leaving the console input available.
            CheckpointWindowLifetime lifetime;
            winrt::check_pointer(lifetime.Ready.get());
            winrt::check_pointer(lifetime.Destroyed.get());
            auto host = ::CreateXamlWindow(window, 0, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN);
            winrt::check_pointer(host);
            auto closeHost = Mile::ScopeExitTaskHandler([&]() { if (::IsWindow(host)) ::DestroyWindow(host); });
            winrt::check_bool(::SetWindowSubclass(host, CheckpointWindowLifetime::Subclass,
                0x4e424350, reinterpret_cast<DWORD_PTR>(&lifetime)));
            const bool chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
            ::SetWindowTextW(host, chinese ? L"检查点管理 - HCSBox" : L"Checkpoint manager - HCSBox");
            winrt::Windows::UI::Xaml::Controls::Grid root;
            winrt::Windows::UI::Xaml::Controls::TextBlock loading;
            loading.Text(chinese ? L"正在读取检查点…" : L"Loading checkpoints…");
            loading.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Center);
            loading.VerticalAlignment(winrt::Windows::UI::Xaml::VerticalAlignment::Center);
            root.Children().Append(loading);
            auto loaded = root.Loaded(winrt::auto_revoke, [&](auto const&, auto const&) { ::SetEvent(lifetime.Ready.get()); });
            winrt::check_hresult(::SetXamlWindowContent(host, winrt::get_abi(root)));
            MONITORINFO monitor{sizeof(MONITORINFO)};
            winrt::check_bool(::GetMonitorInfoW(::MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor));
            const auto dpi = ::GetDpiForWindow(host);
            const auto width = (std::min)(::MulDiv(800, dpi, USER_DEFAULT_SCREEN_DPI), static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
            const auto height = (std::min)(::MulDiv(860, dpi, USER_DEFAULT_SCREEN_DPI), static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
            ::SetWindowPos(host, nullptr, monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2,
                monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2, width, height, SWP_NOZORDER);
            ::ShowWindow(host, SW_SHOW);
            if (testHostReady) testHostReady(host);
            auto ui = winrt::apartment_context();
            const bool ready = co_await winrt::resume_on_signal(lifetime.Ready.get(), std::chrono::seconds(5));
            co_await ui;
            if (lifetime.Closed || !::IsWindow(host)) co_return;
            if (!ready || !root.IsLoaded() || !root.XamlRoot())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"The checkpoint window did not finish loading.");
            std::exception_ptr Failure;
            try
            {
                co_await NanaBox::ShowNativeCheckpointManager(root,std::move(operations),true,
                    // Finish the XAML Click event before closing its island.
                    [host]() { if (::IsWindow(host)) ::PostMessageW(host, WM_CLOSE, 0, 0); });
            }
            catch (...) { Failure = std::current_exception(); }
            // Manager completion can run reentrantly during island unloading.
            // Keep its subclass state and owner-thread XAML references alive
            // until the host finishes WM_NCDESTROY; do not destroy it twice.
            if (!lifetime.Closed) winrt::check_bool(::PostMessageW(host, WM_CLOSE, 0, 0));
            co_await winrt::resume_on_signal(lifetime.Destroyed.get());
            co_await ui;
            if (Failure) std::rethrow_exception(Failure);
            winrt::check_hresult(lifetime.CloseFailure);
    }

    winrt::fire_and_forget ShowOwnerCheckpoints(HWND window,
        std::shared_ptr<NanaBox::NativeCheckpointOwnerQueue> queue)
    {
        if(!queue||queue->DialogOpen.exchange(true))co_return;
        auto release=Mile::ScopeExitTaskHandler([queue](){queue->DialogOpen.store(false);});
        try
        {
            NanaBox::NativeCheckpointViewOperations operations;
            operations.Read=[queue](){return NanaBox::ReadNativeCheckpointManagementTree([queue](nlohmann::json const& request){return queue->Execute(request);});};
            operations.Execute=[queue](nlohmann::json const& request){return queue->Execute(request);};
            co_await ShowCheckpointWindow(window,std::move(operations));
        }
        catch(...){if(::IsWindow(window))::ShowErrorMessageDialog(Mile::WinRT::ToHResultError());}
    }
    winrt::fire_and_forget RequestForcedPower(HWND Window, bool Restart)
    {
        try
        {
            auto Answer = co_await ::ShowModernMessageBoxAsync(Window,
                ::NanaBox::GetAppLocalizedString(Restart ? L"MainWindow/ForceRestartConfirm" : L"MainWindow/ForcePowerOffConfirm"),
                L"HCSBox", MB_YESNO | MB_ICONWARNING);
            if (Answer == IDYES && ::IsWindow(Window))
                ::PostMessageW(Window, WM_COMMAND, MAKEWPARAM(Restart ? NanaBox::MainWindowCommands::ConfirmedForceRestart : NanaBox::MainWindowCommands::ConfirmedPowerOff, BN_CLICKED), 0);
        }
        catch (...) { ::ShowErrorMessageDialog(Window, Mile::WinRT::ToHResultError()); }
    }
}

int NanaBox::RunCheckpointWindowCloseTest(std::wstring const& Mode, std::wstring const& ReportPath)
{
    // Explicit no-VM fixture: use the exact production owned/modeless host,
    // with callbacks that cannot reach a worker, disk or runtime operation.
    if (Mode != L"normal" && Mode != L"throw" && Mode != L"slow" && Mode != L"lifecycle") return ERROR_INVALID_PARAMETER;
    if (!std::filesystem::path(ReportPath).is_absolute()) return ERROR_INVALID_PARAMETER;
    struct Report
    {
        winrt::handle File;
        std::mutex Gate;
        void Write(nlohmann::json Value)
        {
            std::lock_guard lock(Gate);
            Value["ThreadId"] = ::GetCurrentThreadId();
            auto Text = Value.dump() + "\n";
            DWORD Written = 0;
            winrt::check_bool(::WriteFile(File.get(), Text.data(), static_cast<DWORD>(Text.size()), &Written, nullptr));
            if (Written != Text.size()) winrt::throw_hresult(E_FAIL);
            ::FlushFileBuffers(File.get());
        }
    };
    try
    {
        auto report = std::make_shared<Report>();
        report->File.attach(::CreateFileW(ReportPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        winrt::check_bool(static_cast<bool>(report->File));
        report->Write({{"Stage","Started"},{"Mode",winrt::to_string(Mode)},{"NoVm",true}});
        auto owner = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
        winrt::check_pointer(owner);
        auto close = Mile::ScopeExitTaskHandler([owner]() { if (::IsWindow(owner)) ::DestroyWindow(owner); });
        ::SetWindowTextW(owner, L"Checkpoint close test owner - no VM");
        winrt::Windows::UI::Xaml::Controls::Grid root;
        winrt::Windows::UI::Xaml::Controls::TextBlock status;
        status.Text(L"No VM. Close the owned checkpoint window first. This owner must remain open; close it last.");
        status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        root.Children().Append(status);
        NativeCheckpointViewOperations operations;
        operations.Read = [Mode,report]() -> nlohmann::json
        {
            report->Write({{"Stage","ReadStarted"}});
            if (Mode == L"slow") ::Sleep(5000);
            if (Mode == L"throw")
            {
                report->Write({{"Stage","ReadThrow"}});
                throw winrt::hresult_error(E_FAIL, L"Injected initial checkpoint read failure (no VM).");
            }
            report->Write({{"Stage","ReadReturned"}});
            return {{"Revision",1},{"Checkpoints",nlohmann::json::array()},
                {"CurrentParentId",""},{"PendingOperation",nullptr}};
        };
        operations.Execute = [report](nlohmann::json const&) -> nlohmann::json
        {
            report->Write({{"Stage","ExecuteRejected"}});
            throw winrt::hresult_access_denied(L"The close fixture rejects every checkpoint operation.");
        };
        auto drive = [](HWND owner, NativeCheckpointViewOperations operations,
            std::shared_ptr<Report> report) -> winrt::fire_and_forget
        {
            auto ui = winrt::apartment_context();
            winrt::hresult result{S_OK};
            try { co_await ShowCheckpointWindow(owner, std::move(operations)); }
            catch (...) { result = winrt::to_hresult(); }
            co_await ui;
            try
            {
                report->Write({{"Stage","ManagerCompleted"},{"HResult",static_cast<std::uint32_t>(result)},
                    {"OwnerAlive",::IsWindow(owner) != FALSE}});
            }
            catch (...) { ::OutputDebugStringW(L"Checkpoint close fixture report failed.\n"); }
        };
        auto lifecycleResult = std::make_shared<std::atomic<int>>(ERROR_GEN_FAILURE);
        auto driveLifecycle = [](HWND owner, std::shared_ptr<Report> report,
            std::shared_ptr<std::atomic<int>> lifecycleResult) -> winrt::fire_and_forget
        {
            auto ui = winrt::apartment_context();
            try
            {
                constexpr unsigned CycleCount = 10;
                for (unsigned cycle = 0; cycle < CycleCount; ++cycle)
                {
                    auto readStarted = std::make_shared<winrt::handle>(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                    winrt::check_pointer(readStarted->get());
                    auto readActive = std::make_shared<std::atomic_bool>(false);
                    auto closePosted = std::make_shared<std::atomic_bool>(false);
                    auto closeDuringRead = std::make_shared<std::atomic_bool>(false);
                    auto cycleReport = [report, cycle](nlohmann::json value)
                    {
                        value["Cycle"] = cycle + 1;
                        report->Write(std::move(value));
                    };
                    NativeCheckpointViewOperations operations;
                    operations.Read = [readStarted, readActive, cycleReport, cycle]()
                    {
                        readActive->store(true, std::memory_order_release);
                        cycleReport({{"Stage", "ReadStarted"}});
                        ::SetEvent(readStarted->get());
                        // First cycle covers a slow read; later short reads make
                        // repeated open/close cycles exercise the same lifecycle quickly.
                        ::Sleep(cycle == 0 ? 5000 : 250);
                        readActive->store(false, std::memory_order_release);
                        cycleReport({{"Stage", "ReadReturned"}});
                        return nlohmann::json{{"Revision", 1}, {"Checkpoints", nlohmann::json::array()},
                            {"CurrentParentId", ""}, {"PendingOperation", nullptr}};
                    };
                    operations.Execute = [cycleReport](nlohmann::json const&) -> nlohmann::json
                    {
                        cycleReport({{"Stage", "ExecuteRejected"}});
                        throw winrt::hresult_access_denied(L"The lifecycle fixture rejects every checkpoint operation.");
                    };

                    std::thread closer;
                    winrt::hresult result{S_OK};
                    try
                    {
                        co_await ShowCheckpointWindow(owner, std::move(operations),
                            [readStarted, readActive, closePosted, closeDuringRead, cycleReport, &closer](HWND host)
                            {
                                // This fixture-only worker posts WM_CLOSE solely
                                // to the exact owned host supplied by the helper.
                                closer = std::thread([host, readStarted, readActive, closePosted, closeDuringRead, cycleReport]()
                                {
                                    auto waited = ::WaitForSingleObject(readStarted->get(), 10000);
                                    if (waited != WAIT_OBJECT_0)
                                    {
                                        auto waitError = waited == WAIT_TIMEOUT ? ERROR_TIMEOUT : ::GetLastError();
                                        ::SetLastError(ERROR_SUCCESS);
                                        auto closeQueued = ::PostMessageW(host, WM_CLOSE, 0, 0) != FALSE;
                                        auto closeError = closeQueued ? ERROR_SUCCESS : ::GetLastError();
                                        try
                                        {
                                            cycleReport({{"Stage", "CloseWaitFailed"},
                                                {"Result", waitError},
                                                {"HostClosePosted", closeQueued}, {"HostCloseError", closeError}});
                                        }
                                        catch (...) { ::OutputDebugStringW(L"Checkpoint lifecycle fixture report failed.\n"); }
                                        return;
                                    }
                                    ::Sleep(25);
                                    auto duringRead = readActive->load(std::memory_order_acquire);
                                    closeDuringRead->store(duringRead, std::memory_order_release);
                                    ::SetLastError(ERROR_SUCCESS);
                                    auto posted = ::PostMessageW(host, WM_CLOSE, 0, 0) != FALSE;
                                    auto error = posted ? ERROR_SUCCESS : ::GetLastError();
                                    closePosted->store(posted, std::memory_order_release);
                                    try
                                    {
                                        cycleReport({{"Stage", "ManagerClosePosted"},
                                            {"DuringRead", duringRead}, {"Posted", posted}, {"Error", error}});
                                    }
                                    catch (...) { ::OutputDebugStringW(L"Checkpoint lifecycle fixture report failed.\n"); }
                                });
                            });
                    }
                    catch (...) { result = winrt::to_hresult(); }
                    if (closer.joinable()) closer.join();
                    if (FAILED(result))
                        throw winrt::hresult_error(result, L"The owned checkpoint manager did not complete its close cycle.");
                    auto ownerAlive = ::IsWindow(owner) != FALSE;
                    cycleReport({{"Stage", "ManagerCompleted"}, {"HResult", static_cast<std::uint32_t>(result)},
                        {"OwnerAlive", ownerAlive}, {"ClosePosted", closePosted->load(std::memory_order_acquire)},
                        {"CloseDuringRead", closeDuringRead->load(std::memory_order_acquire)}});
                    if (!ownerAlive || !closePosted->load(std::memory_order_acquire)||
                        !closeDuringRead->load(std::memory_order_acquire))
                        throw winrt::hresult_error(E_FAIL, L"The fixture did not confirm manager closure while its owner remained alive.");
                }
                report->Write({{"Stage", "LifecycleCompleted"}, {"CycleCount", 10}});
                lifecycleResult->store(ERROR_SUCCESS, std::memory_order_release);
            }
            catch (winrt::hresult_error const& error)
            {
                lifecycleResult->store(static_cast<int>(error.code()), std::memory_order_release);
                try { report->Write({{"Stage", "LifecycleFailed"}, {"HResult", static_cast<std::uint32_t>(error.code())}}); }
                catch (...) { ::OutputDebugStringW(L"Checkpoint lifecycle fixture report failed.\n"); }
            }
            catch (...)
            {
                lifecycleResult->store(static_cast<int>(winrt::to_hresult()), std::memory_order_release);
                try { report->Write({{"Stage", "LifecycleFailed"}, {"HResult", static_cast<std::uint32_t>(winrt::to_hresult())}}); }
                catch (...) { ::OutputDebugStringW(L"Checkpoint lifecycle fixture report failed.\n"); }
            }
            co_await ui;
            if (::IsWindow(owner))
            {
                ::SetLastError(ERROR_SUCCESS);
                if (!::PostMessageW(owner, WM_CLOSE, 0, 0))
                    lifecycleResult->store(static_cast<int>(::GetLastError() ? ::GetLastError() : ERROR_GEN_FAILURE),
                        std::memory_order_release);
            }
        };
        auto started = std::make_shared<bool>(false);
        auto loaded = root.Loaded(winrt::auto_revoke, [owner,operations,report,drive,driveLifecycle,lifecycleResult,Mode,started](auto const&,auto const&)
        {
            if (*started) return;
            *started = true;
            if (Mode == L"lifecycle") driveLifecycle(owner,report,lifecycleResult);
            else drive(owner,operations,report);
        });
        winrt::check_hresult(::SetXamlWindowContent(owner, winrt::get_abi(root)));
        auto result = ::ShowXamlWindow(owner, 640, 240, nullptr);
        auto finalResult = Mode == L"lifecycle" ? lifecycleResult->load(std::memory_order_acquire) : result;
        report->Write({{"Stage","OwnerMessageLoopEnded"},{"Result",result},{"FixtureResult",finalResult}});
        return finalResult;
    }
    catch (...) { return static_cast<int>(winrt::to_hresult()); }
}

NanaBox::MainWindow::MainWindow(
    std::wstring const& ConfigurationFilePath, bool ConnectExisting) :
    VirtualMachineRuntime(ConfigurationFilePath), m_ConnectedRuntime(ConnectExisting)
{

}

int NanaBox::MainWindow::OnCreate(
    LPCREATESTRUCT lpCreateStruct)
{
    UNREFERENCED_PARAMETER(lpCreateStruct);

    if (this->DefWindowProcW() != 0)
    {
        return -1;
    }

    this->m_ApplicationIcon.LoadIconW(
        MAKEINTRESOURCE(IDI_NANABOX),
        256,
        256,
        LR_SHARED);

    this->SetIcon(this->m_ApplicationIcon, TRUE);
    this->SetIcon(this->m_ApplicationIcon, FALSE);

    this->m_MainWindowControl =
        winrt::make<winrt::NanaBox::implementation::MainWindowControl>(
            this->m_hWnd);

    if (FAILED(::SetXamlWindowContent(
        this->m_hWnd,
        winrt::get_abi(this->m_MainWindowControl))))
    {
        return -1;
    }

    std::wstring initializationStage = ConsoleUiText(L"InitializeRuntime", L"Initialize runtime", L"初始化虚拟机运行时").c_str();
    try
    {
        this->m_CheckpointQueue=std::make_shared<NativeCheckpointOwnerQueue>(this->m_hWnd);
        this->m_ProcessQueue=std::make_shared<HcsProcessOwnerQueue>(this->m_hWnd);
        ::ShutdownBlockReasonCreate(
            this->m_hWnd,
            ::NanaBox::GetAppLocalizedString(
                L"ExitConfirmationPage/GridTitleTextBlock/Text").c_str());

        this->InitializeVirtualMachine();
        this->InitializeDisplayZoom();
        this->m_RedirectKeyboardNavigation =
            this->m_Configuration.Keyboard.RedirectKeyCombinations;

        initializationStage = ConsoleUiText(L"InitializeRdpPlatform", L"Initialize RDP platform", L"初始化远程桌面平台").c_str();
        winrt::check_hresult(::RDPBASE_CreateInstance(
            nullptr,
            CLSID_RDPRuntimeSTAContext,
            IID_IRDPENCPlatformContext,
            this->m_PlatformContext.put_void()));
        winrt::check_hresult(this->m_PlatformContext->InitializeInstance());

        initializationStage = ConsoleUiText(L"InitializeRdpClient", L"Initialize RDP client", L"初始化远程桌面客户端").c_str();
        this->RdpClientInitialize();
    }
    catch (...)
    {
        auto error = Mile::WinRT::ToHResultError();
        ::ShowErrorMessageDialog(winrt::hresult_error(error.code(), std::wstring(initializationStage) + L": " + error.message().c_str()));
        return -1;
    }

    return 0;
}

void NanaBox::MainWindow::OnCommand(
    UINT uNotifyCode,
    int nID,
    ATL::CWindow wndCtl)
{
    UNREFERENCED_PARAMETER(wndCtl);

    if (this->m_ConnectedRuntime)
    {
        std::string command;
        using namespace NanaBox::MainWindowCommands;
        switch (nID)
        {
        case StartVirtualMachine:
            try
            {
                this->RefreshConnectedRuntime();
                if (!this->m_RuntimeStatusKnown || !this->m_RuntimeCanStart)
                    throw winrt::hresult_error(E_PENDING, L"Refresh the stopped runtime before starting it.");
                auto service = this->FindConnectedService();
                if (service.is_null()) throw winrt::hresult_error(E_PENDING);
                (void)ExecuteRuntimeServiceAction({{"Action", "Start"}, {"Root", service.at("Root")},
                    {"ServiceName", service.at("ServiceName")}, {"Id", service.at("Id")}});
                this->m_RuntimeCanStart = false;
                this->m_RuntimeStatusKnown = false;
                this->UpdatePowerControls();
            }
            catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
            return;
        case PauseVirtualMachine: command = "Pause"; break;
        case ResumeVirtualMachine: command = "Resume"; break;
        case RestartVirtualMachine: command = "Restart"; break;
        case ShutdownVirtualMachine: command = "Shutdown"; break;
        case ConfirmedPowerOff: command = "ForcePowerOff"; break;
        case ConfirmedForceRestart: command = "ForceRestart"; break;
        case SaveVirtualMachine: command = "Save"; break;
        case PowerOffVirtualMachine: RequestForcedPower(this->m_hWnd, false); return;
        case ForceRestartVirtualMachine: RequestForcedPower(this->m_hWnd, true); return;
        }
        if (!command.empty())
        {
            try
            {
                this->RefreshConnectedRuntime();
                if (!this->m_RuntimeStatusKnown) throw winrt::hresult_error(E_PENDING, L"The runtime status is unavailable.");
                this->ConnectedRequest(command); this->RefreshConnectedRuntime();
            }
            catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
            return;
        }
    }

    switch (nID)
    {
    case NanaBox::MainWindowCommands::StartVirtualMachine:
        if (!this->m_ConnectedRuntime && this->m_RuntimeCanStart && !this->m_VirtualMachineRunning)
            this->StartStoppedVirtualMachine();
        break;
    case NanaBox::MainWindowCommands::OpenSerialTerminal2:
    case NanaBox::MainWindowCommands::OpenSerialTerminal:
    {
        try
        {
            if (this->m_ConnectedRuntime) this->RefreshConnectedRuntime();
            unsigned index = nID == NanaBox::MainWindowCommands::OpenSerialTerminal2 ? 1u : 0u;
            auto const& ports = this->m_Configuration.ComPorts;
            auto const& pipe = index ? ports.ComPort2 : ports.ComPort1;
            if (this->CanOpenSerialTerminal(pipe))
            {
                if (this->m_ConnectedRuntime)
                {
                    auto status = this->ConnectedRequest("Status");
                    auto address = status.value(index ? "SerialRelay2" : "SerialRelay1", std::string());
                    if (address.empty()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                        L"The runtime serial relay is unavailable. Check the worker version and COM configuration.");
                    SerialTerminal::OpenBroker(std::wstring(winrt::to_hstring(address)), index + 1);
                }
                else
                {
                    this->m_SerialPipes[index] = pipe;
                    this->m_SerialTerminals[index].Open(Mile::ToWideString(CP_UTF8, pipe), index + 1,
                        SerialRelayPowerPolicy::ShouldSuspend(this->m_RuntimeStatusKnown, this->m_VirtualMachineRunning,
                            this->m_VirtualMachinePaused, this->m_PowerTransitionPending));
                }
            }
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
        break;
    }
    case NanaBox::MainWindowCommands::EnterBasicSession:
    {
        if (!this->m_RdpClient) break;
        this->m_RdpClientMode = RdpClientMode::BasicSession;
        this->m_NeedRdpClientModeChange = true;
        if (this->m_ConnectedRuntime) this->m_VirtualMachineNeverConnected = false;

        this->m_RdpClient->Disconnect();

        break;
    }
    case NanaBox::MainWindowCommands::EnterEnhancedSession:
    {
        if (!this->m_RdpClient) break;
        this->m_RdpClientMode = RdpClientMode::EnhancedSession;
        this->m_NeedRdpClientModeChange = true;
        if (this->m_ConnectedRuntime) this->m_VirtualMachineNeverConnected = false;

        this->m_RdpClient->Disconnect();

        break;
    }
    case NanaBox::MainWindowCommands::EnterFullScreen:
    {
        if (!this->m_RdpClient) break;
        this->m_RdpClient->FullScreen(true);

        break;
    }
    case NanaBox::MainWindowCommands::PauseVirtualMachine:
    case NanaBox::MainWindowCommands::ResumeVirtualMachine:
    {
        try
        {
            if (this->m_VirtualMachineRunning && !this->m_PowerTransitionPending)
                this->SetVirtualMachinePaused(nID == NanaBox::MainWindowCommands::PauseVirtualMachine);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
        this->UpdatePowerControls();
        break;
    }
    case NanaBox::MainWindowCommands::RestartVirtualMachine:
    case NanaBox::MainWindowCommands::ConfirmedForceRestart:
    case NanaBox::MainWindowCommands::ConfirmedPowerOff:
    case NanaBox::MainWindowCommands::ForceRestartVirtualMachine:
    case NanaBox::MainWindowCommands::ShutdownVirtualMachine:
    case NanaBox::MainWindowCommands::PowerOffVirtualMachine:
    case NanaBox::MainWindowCommands::SaveVirtualMachine:
    {
        if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine ||
            (this->m_PowerTransitionPending && nID != NanaBox::MainWindowCommands::PowerOffVirtualMachine &&
                nID != NanaBox::MainWindowCommands::ForceRestartVirtualMachine &&
                nID != NanaBox::MainWindowCommands::ConfirmedForceRestart && nID != NanaBox::MainWindowCommands::ConfirmedPowerOff)) break;
        try
        {
            if (nID == NanaBox::MainWindowCommands::RestartVirtualMachine ||
                nID == NanaBox::MainWindowCommands::ShutdownVirtualMachine)
            {
                NanaBox::RequestVmStop(nID == NanaBox::MainWindowCommands::RestartVirtualMachine,
                    this->m_PowerTransitionPending, this->m_VirtualMachineRestarting,
                    [&]() { this->RequestShutdown(); });
            }
            else if (nID == NanaBox::MainWindowCommands::SaveVirtualMachine)
                this->SaveAndCloseVirtualMachine();
            else if (nID == NanaBox::MainWindowCommands::ConfirmedPowerOff || nID == NanaBox::MainWindowCommands::ConfirmedForceRestart)
            {
                NanaBox::RequestVmStop(nID == NanaBox::MainWindowCommands::ConfirmedForceRestart,
                    this->m_PowerTransitionPending, this->m_VirtualMachineRestarting,
                    [&]() { this->ForcePowerOff(); });
            }
            else RequestForcedPower(this->m_hWnd, nID == NanaBox::MainWindowCommands::ForceRestartVirtualMachine);
        }
        catch (...)
        {
            ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError());
        }
        this->UpdatePowerControls();
        break;
    }
    case NanaBox::MainWindowCommands::NativeCheckpoints:
    {
        ShowOwnerCheckpoints(this->m_hWnd,this->m_CheckpointQueue);
        break;
    }
    case NanaBox::MainWindowCommands::VirtualMachineSettings:
    {
        if (!this->m_VirtualMachineRunning || this->m_PowerTransitionPending) break;
        ::ShowVirtualMachineSettingsWindow(
            this->m_hWnd,
            this->m_ConfigurationFilePath,
            Mile::ToWideString(CP_UTF8, this->m_Configuration.Name),
            this);

        break;
    }
    case NanaBox::MainWindowCommands::RedirectKeyboardNavigation:
    case NanaBox::MainWindowCommands::ReleaseKeyboardNavigation:
    {
        if (!this->m_RdpClient) break;
        this->m_RedirectKeyboardNavigation =
            nID == NanaBox::MainWindowCommands::RedirectKeyboardNavigation;
        this->m_NeedRdpClientModeChange = true;

        this->m_RdpClient->Disconnect();

        break;
    }
    case NanaBox::MainWindowCommands::RestoreVirtualMachineWindowSize:
    {
        this->ShowWindow(SW_RESTORE);

        UINT DpiValue = ::GetDpiForWindow(this->m_hWnd);
        UINT RdpDpiValue = static_cast<UINT>(::MulDiv(USER_DEFAULT_SCREEN_DPI,
            NanaBox::EffectiveDisplayScale(this->m_Configuration.VideoMonitor,
                static_cast<std::uint32_t>(::MulDiv(100, DpiValue, USER_DEFAULT_SCREEN_DPI)),
                this->m_RdpClientMode == RdpClientMode::BasicSession), 100));

        RECT WindowRect;
        winrt::check_bool(this->GetWindowRect(&WindowRect));
        RECT ClientRect;
        winrt::check_bool(this->GetClientRect(&ClientRect));
        WindowRect.right += ::MulDiv(
            this->m_Configuration.VideoMonitor.HorizontalResolution,
            RdpDpiValue,
            USER_DEFAULT_SCREEN_DPI) - ClientRect.right;
        WindowRect.bottom += ::MulDiv(
            this->m_Configuration.VideoMonitor.VerticalResolution,
            RdpDpiValue,
            USER_DEFAULT_SCREEN_DPI) + ::MulDiv(
                this->m_RecommendedMainWindowControlHeight,
                DpiValue,
                USER_DEFAULT_SCREEN_DPI) - ClientRect.bottom;

        this->SetWindowPos(
            nullptr,
            &WindowRect,
            SWP_NOZORDER | SWP_NOACTIVATE);

        break;
    }
    case NanaBox::MainWindowCommands::TypeClipboardText:
    {
        try
        {
            if (!this->m_VirtualMachineRunning || this->m_VirtualMachinePaused ||
                this->m_PowerTransitionPending || !this->m_RdpClient ||
                this->m_RdpClient->Connected() != 1)
                throw winrt::hresult_error(E_FAIL, L"The virtual machine console is not connected or is paused.");
            std::wstring Text;
            {
                winrt::check_bool(::OpenClipboard(this->m_hWnd));
                auto Close = Mile::ScopeExitTaskHandler([]() { ::CloseClipboard(); });
                auto Data = ::GetClipboardData(CF_UNICODETEXT);
                if (!Data) throw winrt::hresult_invalid_argument(L"The clipboard does not contain text.");
                auto Buffer = static_cast<wchar_t const*>(::GlobalLock(Data));
                winrt::check_pointer(Buffer);
                auto Unlock = Mile::ScopeExitTaskHandler([&]() { ::GlobalUnlock(Data); });
                auto Capacity = (std::min)(::GlobalSize(Data) / sizeof(wchar_t), std::size_t{4097});
                std::size_t Length = 0;
                while (Length < Capacity && Buffer[Length]) ++Length;
                if (Length == Capacity)
                    throw winrt::hresult_invalid_argument(L"Clipboard text is invalid or exceeds 4096 characters.");
                Text.assign(Buffer, Length);
            }
            if (this->m_ClipboardInput.valid())
                throw winrt::hresult_error(E_PENDING, L"Clipboard input is already in progress.");
            if (Text.empty()) break;
            if (this->m_Configuration.GuestType == NanaBox::GuestType::Windows &&
                this->m_Configuration.Keyboard.ClipboardWindowsUnicode)
            {
                auto Id = this->GuestRuntimeId();
                auto Enhanced = this->m_RdpClientMode != RdpClientMode::BasicSession;
                auto Stop = std::make_shared<std::atomic<bool>>(false);
                this->m_ClipboardInputGeneration = this->m_VirtualMachineGeneration;
                if (!this->SetTimer(NanaBox::MainWindowTimerEvents::ClipboardInput, 100))
                    winrt::throw_last_error();
                try
                {
                    this->m_ClipboardInput = std::async(std::launch::async,
                        [Id, Enhanced, Stop, Text = std::move(Text)]()
                        {
                            try
                            {
                                NanaBox::TypeGuestUnicodeText(Id, Text, Enhanced, *Stop);
                                return std::wstring();
                            }
                            catch (...) { return std::wstring(Mile::WinRT::ToHResultError().message().c_str()); }
                        });
                    this->m_ClipboardInputStop = std::move(Stop);
                }
                catch (...)
                {
                    this->KillTimer(NanaBox::MainWindowTimerEvents::ClipboardInput);
                    throw;
                }
                this->UpdatePowerControls();
                this->m_RdpClientWindow.SetFocus();
                break;
            }
            std::vector<NanaBox::KeyboardTextBatch> Batches;
            try { Batches = NanaBox::EncodeKeyboardText(Text, this->m_Configuration.Keyboard.ClipboardKeyboardLayout,
                this->m_Configuration.GuestType == NanaBox::GuestType::Linux && this->m_Configuration.Keyboard.ClipboardGtkUnicode); }
            catch (std::invalid_argument const& Error)
            { throw winrt::hresult_invalid_argument(winrt::to_hstring(Error.what())); }
            if (Batches.empty()) break;
            for (auto const& Batch : Batches)
            {
                VARIANT_BOOL KeyUp[20]{};
                LONG KeyData[20]{};
                for (std::size_t I = 0; I < Batch.size(); ++I)
                {
                    KeyUp[I] = Batch[I].KeyUp ? VARIANT_TRUE : VARIANT_FALSE;
                    KeyData[I] = static_cast<LONG>(1u |
                        (static_cast<std::uint32_t>(Batch[I].ScanCode) << 16) |
                        (Batch[I].Extended ? 0x01000000u : 0u) |
                        (Batch[I].KeyUp ? 0xc0000000u : 0u));
                }
                this->m_RdpClient->SendKeys(static_cast<LONG>(Batch.size()), KeyUp, KeyData);
            }
            this->m_RdpClientWindow.SetFocus();
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
        break;
    }
    case NanaBox::MainWindowCommands::CopyScreenshot:
    case NanaBox::MainWindowCommands::ToggleRecording:
    {
        bool Recording = nID == NanaBox::MainWindowCommands::ToggleRecording;
        auto Control = winrt::get_self<
            winrt::NanaBox::implementation::MainWindowControl>(
                this->m_MainWindowControl);
        Control->SetToggleState(Control->RecordVideoButton(), this->m_Recording.load());
        if (uNotifyCode == NanaBox::MainWindowNotifications::CaptureStateChanged)
        {
            if (!Recording && this->m_Screenshot)
            {
                winrt::DataPackage Data;
                Data.SetBitmap(winrt::RandomAccessStreamReference::
                    CreateFromStream(this->m_Screenshot));
                winrt::Clipboard::SetContent(Data);
                winrt::Clipboard::Flush();
                this->m_Screenshot = nullptr;
            }
            if (!Recording || !this->m_Recording)
            {
                (Recording ? this->m_RecordingThread :
                    this->m_ScreenshotThread).close();
            }
        }
        else
        {
            this->StartCapture(Recording);
        }
        Control->RecordVideoButton().IsEnabled(this->m_Recording || !this->m_RecordingThread);
        break;
    }
    case NanaBox::MainWindowCommands::CreateVirtualHardDisk:
    {
        ::ShowNewVirtualHardDiskDialog(this->m_hWnd);

        break;
    }
    case NanaBox::MainWindowCommands::ResizeVirtualHardDisk:
    {
        ::ShowResizeVirtualHardDiskDialog(this->m_hWnd);

        break;
    }
    case NanaBox::MainWindowCommands::CompactVirtualHardDisk:
    {
        ::ShowCompactVirtualHardDiskDialog(this->m_hWnd);

        break;
    }
    case NanaBox::MainWindowCommands::About:
    {
        ::ShowAboutDialog(this->m_hWnd);

        break;
    }
    default:
        break;
    }
}

void NanaBox::MainWindow::StartCapture(_In_ bool Recording)
{
    winrt::handle& Thread = Recording ?
        this->m_RecordingThread : this->m_ScreenshotThread;
    winrt::handle& Stop = Recording ?
        this->m_RecordingStop : this->m_ScreenshotStop;
    if (Thread)
    {
        if (Recording)
        {
            ::SetEvent(Stop.get());
        }
        return;
    }
    try
    {
        std::wstring FilePath;
        if (Recording)
        {
            COMDLG_FILTERSPEC Type = {};
            Type.pszName = L"MP4 (*.mp4)";
            Type.pszSpec = L"*.mp4";
            LPWSTR RawFilePath = nullptr;
            HRESULT Result = ::ShowFileDialog(
                this->m_hWnd,
                TRUE,
                1,
                &Type,
                nullptr,
                L"mp4",
                nullptr,
                &RawFilePath);
            if (Result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            {
                return;
            }
            winrt::check_hresult(Result);
            auto FreeFilePath = Mile::ScopeExitTaskHandler([RawFilePath]()
            {
                ::CoTaskMemFree(RawFilePath);
            });
            FilePath = RawFilePath;
        }
        winrt::DesktopWindowXamlSource XamlSource = nullptr;
        winrt::copy_from_abi(XamlSource,
            ::GetPropW(this->m_hWnd, L"XamlWindowSource"));
        HWND ToolbarHandle = nullptr;
        winrt::check_hresult(XamlSource.as<
            IDesktopWindowXamlSourceNative>()->get_WindowHandle(&ToolbarHandle));
        Stop.attach(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        winrt::check_bool(Stop.get());
        Thread.attach(Mile::CreateThread([this, Recording, FilePath,
            ToolbarHandle, WindowHandle = this->m_hWnd, StopEvent = Stop.get()]()
        {
            ::SetThreadDescription(::GetCurrentThread(), L"NanaBox capture");
            std::optional<winrt::hresult_error> Error;
            try
            {
                auto Stream = NanaBox::CaptureVirtualMachine(
                    WindowHandle, ToolbarHandle, StopEvent, FilePath, [&]()
                {
                    this->m_Recording = true;
                    ::PostMessageW(WindowHandle, WM_COMMAND, MAKEWPARAM(
                        NanaBox::MainWindowCommands::ToggleRecording,
                        NanaBox::MainWindowNotifications::CaptureStateChanged), 0);
                });
                if (!Recording)
                {
                    this->m_Screenshot = Stream;
                }
            }
            catch (...)
            {
                Error = Mile::WinRT::ToHResultError();
            }
            if (Recording)
            {
                this->m_Recording = false;
            }
            ::PostMessageW(WindowHandle, WM_COMMAND, MAKEWPARAM(
                Recording ? NanaBox::MainWindowCommands::ToggleRecording :
                    NanaBox::MainWindowCommands::CopyScreenshot,
                NanaBox::MainWindowNotifications::CaptureStateChanged), 0);
            if (Error &&
                Error->code() != HRESULT_FROM_WIN32(ERROR_CANCELLED))
            {
                ::ShowErrorMessageDialog(*Error);
            }
        }));
        winrt::check_bool(Thread.get());
    }
    catch (...)
    {
        ::ShowErrorMessageDialog(Mile::WinRT::ToHResultError());
    }
}

void NanaBox::MainWindow::ReloadVirtualMachineSettings(std::function<void(winrt::hstring)> Completion)
{
    this->m_MainWindowControl.Dispatcher().RunAsync(
        winrt::CoreDispatcherPriority::Normal,
        [this, Completion = std::move(Completion)]()
    {
        winrt::hstring Error;
        try { this->TryReloadVirtualMachine(); }
        catch (...) { Error = Mile::WinRT::ToHResultError().message(); }
        if (Completion) Completion(Error);
    });
}

void NanaBox::MainWindow::RequestNetworkDiagnostics(bool Retry, std::function<void(winrt::hstring)> Completion)
{
    this->m_MainWindowControl.Dispatcher().RunAsync(
        winrt::CoreDispatcherPriority::Normal,
        [this, Retry, Completion = std::move(Completion)]()
    {
        winrt::hstring Text;
        try
        {
            if (this->m_MirroredNetworking)
            {
                if (Retry) this->m_MirroredNetworking->RequestRefresh();
                auto Data = nlohmann::json::parse(this->m_MirroredNetworking->Diagnostics());
                Data["RefreshRequested"] = Retry;
                Text = winrt::to_hstring(Data.dump(2));
            }
            else
                Text = winrt::to_hstring(nlohmann::json{{"Mode", "Conventional"},
                    {"RuntimeId", this->m_VirtualMachineGuid}, {"Running", this->m_VirtualMachineRunning},
                    {"MirroredEnabled", this->m_Configuration.MirroredNetworking}}.dump(2));
        }
        catch (...) { Text = winrt::to_hstring(nlohmann::json{{"Error",
            winrt::to_string(Mile::WinRT::ToHResultError().message())}}.dump(2)); }
        if (Completion) Completion(Text);
    });
}

void NanaBox::MainWindow::OnTimer(
    UINT_PTR nIDEvent)
{
    if (nIDEvent == NanaBox::MainWindowTimerEvents::SaveDisplayZoom)
    {
        this->KillTimer(NanaBox::MainWindowTimerEvents::SaveDisplayZoom);
        this->SaveDisplayZoomPreference();
        return;
    }
    if (nIDEvent == 4 && this->m_ConnectedRuntime)
    {
        try { this->RefreshConnectedRuntime(); }
        catch (...) { this->m_RuntimeStatusKnown = false; this->m_RuntimeCanStart = false; this->UpdatePowerControls(); }
        return;
    }
    if (nIDEvent == NanaBox::MainWindowTimerEvents::ClipboardInput)
    {
        if (!this->m_ClipboardInput.valid() ||
            this->m_ClipboardInput.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        this->KillTimer(NanaBox::MainWindowTimerEvents::ClipboardInput);
        this->m_ClipboardInputStop.reset();
        try
        {
            auto Error = this->m_ClipboardInput.get();
            this->UpdatePowerControls();
            if (!Error.empty() && this->m_VirtualMachineRunning &&
                this->m_ClipboardInputGeneration == this->m_VirtualMachineGeneration)
                ::ShowErrorMessageDialog(this->m_hWnd, winrt::hresult_error(E_FAIL, winrt::hstring(Error)));
        }
        catch (...)
        {
            this->UpdatePowerControls();
            ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError());
        }
        return;
    }
    if (nIDEvent == NanaBox::MainWindowTimerEvents::MirroredNetworkStatus)
    {
        if (this->m_MirroredNetworking)
        {
            std::wstring Title = this->m_WindowTitle + L" · " + this->m_RuntimeBuildDiagnostic + (this->m_ConsoleState.empty() ? L"" : L" · " + this->m_ConsoleState) + (PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? L" | 镜像网络：" : L" | Mirrored: ") +
                (this->m_VirtualMachinePaused ? std::wstring(PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? L"已暂停" : L"Paused") : this->m_MirroredNetworking->Status());
            this->SetWindowTextW(Title.c_str());
        }
        return;
    }
    if (nIDEvent == NanaBox::MainWindowTimerEvents::SyncDisplaySettings)
    {
        if (this->m_RdpClientMode == RdpClientMode::BasicSession)
        {
            this->SyncClassicResolution();
            return;
        }
        auto const eligible = [&]()
        {
            return !this->m_ConsoleClosing && !this->m_ManualDisplayZoom &&
                this->m_Configuration.VideoMonitor.EnableContentResizing && !this->IsIconic() &&
                this->m_RdpClientMode == RdpClientMode::EnhancedVideoSyncedSession;
        };
        if (!eligible()) return;
        auto Client = this->m_RdpClient;
        const auto Epoch = this->m_RdpConnectionEpoch;
        auto const current = [&]()
        {
            return EnhancedDisplayRequest{this->m_RdpConnectionEpoch,
                this->m_RecommendedDisplayResolution.cx, this->m_RecommendedDisplayResolution.cy,
                this->m_RecommendedZoomLevel};
        };
        try
        {
            if (!Client || !Client->Connected() || Epoch != this->m_RdpConnectionEpoch ||
                !eligible()) return;
            auto const now = ::GetTickCount64();
            if (this->m_SyncDisplaySettingsCheckPoint > now) return;
            auto const request = current();
            if (request.Width < 200 || request.Height < 200 ||
                !this->m_EnhancedDisplaySubmission.Begin(request)) return;
            this->m_SyncDisplaySettingsCheckPoint = now + 200;
            bool accepted = false;
            try
            {
                Client->UpdateSessionDisplaySettings(request.Width, request.Height,
                    // Physical dimensions are millimeters, not desktop pixels.
                    (std::max)(10, ::MulDiv(request.Width, 2540,
                        USER_DEFAULT_SCREEN_DPI * static_cast<int>(request.Scale))),
                    (std::max)(10, ::MulDiv(request.Height, 2540,
                        USER_DEFAULT_SCREEN_DPI * static_cast<int>(request.Scale))),
                    0, request.Scale, 100);
                accepted = true;
            }
            catch (...) {}
            // A successful dispatch is not framebuffer readback. Retain
            // observed pixels and ignore a completion superseded by reentry.
            this->m_EnhancedDisplaySubmission.Complete(request, current(), accepted && eligible());
        }
        catch (...) { /* ActiveX status may disappear during reconnect. */ }
    }
}

void NanaBox::MainWindow::InitializeDisplayZoom()
{
    // Basic consoles always use physical pixel magnification. Enhanced
    // sessions retain automatic resolution until the user chooses a scale.
    this->m_ManualDisplayZoom = false;
    try
    {
        if (auto Saved = ReadDisplayZoom(::GetAbsolutePath(this->m_ConfigurationFilePath)))
        {
            this->m_DisplayZoom = *Saved;
            this->m_ManualDisplayZoom = ReadManualDisplayZoom(::GetAbsolutePath(this->m_ConfigurationFilePath));
        }
    }
    catch (...)
    {
        this->m_DisplayZoom = 100;
        this->m_DisplayZoomPreferenceStatus = ::NanaBox::GetAppLocalizedString(L"MainWindow/DisplayZoomReadFailed");
    }
    try
    {
        auto Path = ::GetAbsolutePath(this->m_ConfigurationFilePath);
        this->m_ClassicDisplayMode = ReadClassicDisplayMode(Path);
        this->m_ClassicResolutionProbe.RestoreRetryRequired(ReadClassicResolutionRetry(Path));
    }
    catch (...) { this->m_ClassicDisplayMode = DisplayMode::Manual; }
    this->UpdateDisplayZoomControl();
}

void NanaBox::MainWindow::UpdateDisplayZoomControl()
{
    const bool Classic = this->m_RdpClientMode == RdpClientMode::BasicSession;
    const bool ResolutionAllowed = this->m_Configuration.VideoMonitor.EnableContentResizing;
    auto& Probe = this->m_ClassicResolutionProbe;
    Probe.SetResizeAllowed(ResolutionAllowed);
    auto Mode = this->m_ClassicDisplayMode;
    if (!ResolutionAllowed && Mode == DisplayMode::AutoResolution) Mode = DisplayMode::AutoFit;
    auto Control = winrt::get_self<winrt::NanaBox::implementation::MainWindowControl>(this->m_MainWindowControl);
    Control->SetDisplayMode(Classic, static_cast<unsigned>(Mode), ResolutionAllowed, static_cast<LPARAM>(this->m_RdpConnectionEpoch));
    auto Status = this->m_DisplayZoomPreferenceStatus;
    if (Classic && !ResolutionAllowed)
    {
        Status = Status + (Status.empty() ? L"" : L"\n") +
            ConsoleUiText(L"AutoResolutionUnsupported",
                L"Guest resolution changes are disabled for this VM. Classic scaling only changes the local view.",
                L"此虚拟机禁用了客体分辨率变更。经典显示缩放仅调整本地画面。");
    }
    else if (Classic && Mode == DisplayMode::AutoResolution)
    {
        const auto State = Probe.Status();
        using ProbeState = ClassicResolutionProbe::State;
        auto Key = State == ProbeState::Pending ? L"MainWindow/AutoResolutionPending" :
            State == ProbeState::Confirmed ? L"MainWindow/AutoResolutionConfirmed" :
            State == ProbeState::Unavailable ? L"MainWindow/AutoResolutionFallback" :
            Probe.NeedsTick() ? L"MainWindow/AutoResolutionUnknown" : L"MainWindow/AutoResolutionNeedsOptIn";
        auto Fallback = State == ProbeState::Pending ? L"Waiting for the guest to confirm the requested resolution. Using aspect-preserving scaling meanwhile." :
            State == ProbeState::Confirmed ? L"The guest confirmed the requested resolution for this connection." :
            State == ProbeState::Unavailable ? L"The guest did not confirm the resolution change. Using aspect-preserving scaling on this and future connections until you choose Retry." :
            Probe.NeedsTick() ? L"Guest resolution support is unverified. Automatic resolution waits for the first reported desktop size before sending a bounded request." :
            L"This connection is using local scaling. Choose Retry to request a guest resolution change for this connection.";
        Status = Status + (Status.empty() ? L"" : L"\n") + ::NanaBox::GetAppLocalizedString(Key, Fallback);
    }
    if (!this->m_DisplayZoomCanEnlarge && this->m_RdpClient)
    {
        auto Limited = ::NanaBox::GetAppLocalizedString(L"MainWindow/DisplayZoomLimited");
        Status = Status.empty() ? Limited : Status + L"\n" + Limited;
    }
    const bool CanEnlarge = this->m_DisplayZoomCanEnlarge || !this->m_RdpClient;
    Control->SetDisplayZoom(EffectiveConsoleZoom(this->m_DisplayZoom, CanEnlarge), CanEnlarge ? 400 : 100, Status);
}

void NanaBox::MainWindow::SaveDisplayZoomPreference() noexcept
{
    const auto WriteZoom = this->m_DisplayZoomSavePending;
    auto Retry = this->m_ClassicResolutionRetrySavePending;
    if (!WriteZoom && !Retry) return;
    this->m_DisplayZoomSavePending = false;
    this->m_ClassicResolutionRetrySavePending.reset();
    try
    {
        WriteDisplayZoom(::GetAbsolutePath(this->m_ConfigurationFilePath), this->m_DisplayZoom,
            this->m_ClassicDisplayMode, this->m_ManualDisplayZoom, WriteZoom, Retry);
        this->m_DisplayZoomPreferenceStatus = winrt::hstring{};
    }
    catch (...)
    {
        this->m_DisplayZoomPreferenceStatus = ::NanaBox::GetAppLocalizedString(L"MainWindow/DisplayZoomSaveFailed");
    }
    try { this->UpdateDisplayZoomControl(); } catch (...) {}
}

void NanaBox::MainWindow::RememberClassicResolutionRetry(bool Previous)
{
    auto Required = this->m_ClassicResolutionProbe.RetryRequired();
    if (Required == Previous) return;
    this->m_ClassicResolutionRetrySavePending = Required;
    this->SetTimer(NanaBox::MainWindowTimerEvents::SaveDisplayZoom, 350);
}

void NanaBox::MainWindow::SyncClassicResolution()
{
    if (this->m_ConsoleClosing || this->m_RdpClientMode != RdpClientMode::BasicSession) return;
    const bool ResolutionAllowed = this->m_Configuration.VideoMonitor.EnableContentResizing;
    auto& Probe = this->m_ClassicResolutionProbe;
    if (Probe.SetResizeAllowed(ResolutionAllowed)) this->UpdateDisplayZoomControl();
    if (!ResolutionAllowed || this->m_ClassicDisplayMode != DisplayMode::AutoResolution || !Probe.NeedsTick()) return;
    auto Client = this->m_RdpClient;
    const auto Epoch = this->m_RdpConnectionEpoch;
    if (!Client || Client->Connected() != 1 || Epoch != this->m_RdpConnectionEpoch || this->m_ConsoleClosing) return;
    const auto Now = ::GetTickCount64();
    const auto PreviousRetry = Probe.RetryRequired();
    if (Probe.Poll(Now))
    {
        this->RememberClassicResolutionRetry(PreviousRetry);
        this->LayoutDisplayViewport();
        this->UpdateDisplayZoomControl();
        return;
    }
    if (Now < this->m_SyncDisplaySettingsCheckPoint || this->IsIconic()) return;
    const auto Target = this->m_RecommendedDisplayResolution;
    // An already matching framebuffer needs no request and is not evidence of
    // dynamic-resolution support. Only a subsequent matching event confirms.
    if (this->m_RdpClientMode != RdpClientMode::BasicSession ||
        !this->m_Configuration.VideoMonitor.EnableContentResizing ||
        this->m_ClassicDisplayMode != DisplayMode::AutoResolution ||
        this->m_DisplayResolution == Target || !Probe.Begin(Target.cx, Target.cy, Now)) return;
    try
    {
        Client->UpdateSessionDisplaySettings(Target.cx, Target.cy,
            (std::max)(10, ::MulDiv(Target.cx, 254, USER_DEFAULT_SCREEN_DPI * 10)),
            (std::max)(10, ::MulDiv(Target.cy, 254, USER_DEFAULT_SCREEN_DPI * 10)), 0, 100, 100);
        // Do not assign m_DisplayResolution here: S_OK is not readback.
    }
    catch (...)
    {
        if (this->m_ConsoleClosing || Epoch != this->m_RdpConnectionEpoch) return;
        if (!Probe.Fail()) return;
        this->RememberClassicResolutionRetry(PreviousRetry);
        this->LayoutDisplayViewport();
    }
    if (!this->m_ConsoleClosing && Epoch == this->m_RdpConnectionEpoch) this->UpdateDisplayZoomControl();
}

LRESULT NanaBox::MainWindow::OnDisplayModeChanged(UINT, WPARAM Mode, LPARAM PresentedEpoch, BOOL&)
{
    if (this->m_ConsoleClosing || this->m_RdpClientMode != RdpClientMode::BasicSession) return 0;
    if (Mode > static_cast<unsigned>(DisplayMode::AutoResolution)) return 0;
    if (Mode == static_cast<unsigned>(DisplayMode::AutoResolution) &&
        PresentedEpoch != static_cast<LPARAM>(this->m_RdpConnectionEpoch))
    {
        this->UpdateDisplayZoomControl();
        return 0; // A queued choice from the old transport cannot arm this one.
    }
    this->m_ClassicResolutionProbe.SetResizeAllowed(this->m_Configuration.VideoMonitor.EnableContentResizing);
    if (!this->m_ClassicResolutionProbe.Select(
        Mode == static_cast<unsigned>(DisplayMode::AutoResolution), ::GetTickCount64()))
    {
        this->UpdateDisplayZoomControl();
        return 0;
    }
    this->m_ClassicDisplayMode = static_cast<DisplayMode>(Mode);
    this->m_DisplayScrollX = this->m_DisplayScrollY = 0;
    this->LayoutDisplayViewport();
    this->UpdateDisplayZoomControl();
    this->m_DisplayZoomSavePending = true;
    this->SetTimer(NanaBox::MainWindowTimerEvents::SaveDisplayZoom, 350);
    return 0;
}

LRESULT NanaBox::MainWindow::OnDisplayZoomChanged(UINT, WPARAM Percentage, LPARAM, BOOL&)
{
    if (this->m_ConsoleClosing ||
        (this->m_RdpClientMode == RdpClientMode::BasicSession && this->m_ClassicDisplayMode != DisplayMode::Manual)) return 0;
    if (Percentage < 25 || Percentage > 400) return 0;
    const bool CanEnlarge = this->m_DisplayZoomCanEnlarge || !this->m_RdpClient;
    const auto PreviousZoom = EffectiveConsoleZoom(this->m_DisplayZoom, CanEnlarge);
    Percentage = EffectiveConsoleZoom(static_cast<unsigned>(Percentage), CanEnlarge);
    try
    {
        // SmartSizing uses the control's own mouse-coordinate mapping. Never
        // change ZoomLevel or request a different guest desktop resolution.
        if (this->m_RdpClient && !this->m_ManualDisplayZoom && this->m_RdpClientMode != RdpClientMode::BasicSession)
        {
            this->m_RdpClient->SmartSizing(true);
            const auto Width = this->m_RdpClient->DesktopWidth();
            const auto Height = this->m_RdpClient->DesktopHeight();
            if (Width > 0 && Height > 0) this->m_DisplayResolution = CSize(Width, Height);
        }
        RECT View{};
        this->m_DisplayViewport.GetClientRect(&View);
        auto Recenter = [&](int Scroll, int Extent, int Remote)
        {
            const int OldSize = ::MulDiv(Remote, static_cast<int>(PreviousZoom), 100);
            const int OldOrigin = (std::max)(0, (Extent - OldSize) / 2) - Scroll;
            return ::MulDiv(Extent / 2 - OldOrigin, static_cast<int>(Percentage),
                static_cast<int>(PreviousZoom)) - Extent / 2;
        };
        this->m_DisplayScrollX = Recenter(this->m_DisplayScrollX, View.right, this->m_DisplayResolution.cx);
        this->m_DisplayScrollY = Recenter(this->m_DisplayScrollY, View.bottom, this->m_DisplayResolution.cy);
        this->m_DisplayZoom = static_cast<unsigned>(Percentage);
        this->m_ManualDisplayZoom = true;
        this->LayoutDisplayViewport();
        this->UpdateDisplayZoomControl();
        this->m_DisplayZoomSavePending = true;
        this->SetTimer(NanaBox::MainWindowTimerEvents::SaveDisplayZoom, 350);
    }
    catch (...)
    {
        this->m_DisplayZoomPreferenceStatus = ::NanaBox::GetAppLocalizedString(L"MainWindow/DisplayZoomApplyFailed");
        this->UpdateDisplayZoomControl();
    }
    return 0;
}

void NanaBox::MainWindow::LayoutDisplayViewport()
{
    if (this->m_LayingOutDisplayViewport || !this->m_DisplayViewport.IsWindow() || !this->m_RdpClientWindow.IsWindow()) return;
    this->m_LayingOutDisplayViewport = true;
    auto Done = Mile::ScopeExitTaskHandler([&]() { this->m_LayingOutDisplayViewport = false; });
    const bool ClassicFit = this->m_RdpClientMode == RdpClientMode::BasicSession &&
        this->m_ClassicDisplayMode != DisplayMode::Manual;
    // Unsupported remembered resolution mode uses aspect-preserving fit,
    // while retaining its desired selection and displaying the fallback status.
    const bool Manual = this->m_ManualDisplayZoom || this->m_RdpClientMode == RdpClientMode::BasicSession;
    const unsigned Zoom = EffectiveConsoleZoom(this->m_DisplayZoom, this->m_DisplayZoomCanEnlarge);
    int Width = (std::max)(1, ::MulDiv(this->m_DisplayResolution.cx, static_cast<int>(Zoom), 100));
    int Height = (std::max)(1, ::MulDiv(this->m_DisplayResolution.cy, static_cast<int>(Zoom), 100));
    RECT View{};
    if (ClassicFit)
    {
        ::ShowScrollBar(this->m_DisplayViewport, SB_BOTH, FALSE);
        this->m_DisplayViewport.GetClientRect(&View);
        const auto Fit = FitClassicFramebuffer({this->m_DisplayResolution.cx, this->m_DisplayResolution.cy},
            {View.right, View.bottom}, this->m_DisplayZoomCanEnlarge);
        Width = static_cast<int>(Fit.Width);
        Height = static_cast<int>(Fit.Height);
    }
    // A scrollbar can make the other axis overflow. Set both ranges twice so
    // the final client dimensions include the actual non-client scrollbar area.
    for (int Pass = 0; !ClassicFit && Pass != 2; ++Pass)
    {
        this->m_DisplayViewport.GetClientRect(&View);
        SCROLLINFO Horizontal{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        Horizontal.nMax = Manual ? Width - 1 : 0;
        Horizontal.nPage = static_cast<UINT>((std::max)(0L, View.right));
        Horizontal.nPos = this->m_DisplayScrollX;
        ::SetScrollInfo(this->m_DisplayViewport, SB_HORZ, &Horizontal, TRUE);
        SCROLLINFO Vertical{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        Vertical.nMax = Manual ? Height - 1 : 0;
        Vertical.nPage = static_cast<UINT>((std::max)(0L, View.bottom));
        Vertical.nPos = this->m_DisplayScrollY;
        ::SetScrollInfo(this->m_DisplayViewport, SB_VERT, &Vertical, TRUE);
    }
    this->m_DisplayViewport.GetClientRect(&View);
    this->m_DisplayScrollX = Manual && !ClassicFit ? (std::clamp)(this->m_DisplayScrollX, 0, (std::max)(0, Width - static_cast<int>(View.right))) : 0;
    this->m_DisplayScrollY = Manual && !ClassicFit ? (std::clamp)(this->m_DisplayScrollY, 0, (std::max)(0, Height - static_cast<int>(View.bottom))) : 0;
    const int Left = Manual ? (std::max)(0, (static_cast<int>(View.right) - Width) / 2) - this->m_DisplayScrollX : 0;
    const int Top = Manual ? (std::max)(0, (static_cast<int>(View.bottom) - Height) / 2) - this->m_DisplayScrollY : 0;
    this->m_RdpClientWindow.SetWindowPos(nullptr, Left, Top,
        Manual ? Width : View.right, Manual ? Height : View.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    this->RefreshConsolePointerClip();
}

LRESULT CALLBACK NanaBox::MainWindow::DisplayViewportSubclass(HWND Window, UINT Message, WPARAM WParam,
    LPARAM LParam, UINT_PTR Id, DWORD_PTR Data)
{
    auto Self = reinterpret_cast<NanaBox::MainWindow*>(Data);
    if (Message == WM_ERASEBKGND)
    {
        RECT Rect{};
        ::GetClientRect(Window, &Rect);
        ::FillRect(reinterpret_cast<HDC>(WParam), &Rect, reinterpret_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
        return TRUE;
    }
    if (Message == WM_HSCROLL || Message == WM_VSCROLL)
    {
        const bool Horizontal = Message == WM_HSCROLL;
        const int Bar = Horizontal ? SB_HORZ : SB_VERT;
        SCROLLINFO Info{sizeof(SCROLLINFO), SIF_ALL};
        ::GetScrollInfo(Window, Bar, &Info);
        int Position = Info.nPos;
        switch (LOWORD(WParam))
        {
        case SB_LINEUP: Position -= 40; break;
        case SB_LINEDOWN: Position += 40; break;
        case SB_PAGEUP: Position -= static_cast<int>(Info.nPage); break;
        case SB_PAGEDOWN: Position += static_cast<int>(Info.nPage); break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: Position = Info.nTrackPos; break;
        case SB_TOP: Position = Info.nMin; break;
        case SB_BOTTOM: Position = Info.nMax; break;
        default: return 0;
        }
        if (Horizontal) Self->m_DisplayScrollX = Position;
        else Self->m_DisplayScrollY = Position;
        Self->LayoutDisplayViewport();
        return 0;
    }
    if (Message == WM_SIZE) Self->LayoutDisplayViewport();
    if (Message == WM_NCDESTROY) ::RemoveWindowSubclass(Window, DisplayViewportSubclass, Id);
    return ::DefSubclassProc(Window, Message, WParam, LParam);
}

void NanaBox::MainWindow::OnSize(
    UINT nType,
    CSize size)
{
    UNREFERENCED_PARAMETER(nType);
    UNREFERENCED_PARAMETER(size);

    if (nType == SIZE_MINIMIZED)
    {
        this->ReleaseConsolePointerClip();
        return;
    }

    winrt::DesktopWindowXamlSource XamlSource = nullptr;
    winrt::copy_from_abi(
        XamlSource,
        ::GetPropW(this->m_hWnd, L"XamlWindowSource"));
    if (!XamlSource)
    {
        return;
    }

    UINT DpiValue = ::GetDpiForWindow(this->m_hWnd);
    const auto PreviousZoomLevel = this->m_RecommendedZoomLevel;

    this->m_RecommendedZoomLevel = NanaBox::EffectiveDisplayScale(this->m_Configuration.VideoMonitor,
        static_cast<std::uint32_t>(::MulDiv(100, DpiValue, USER_DEFAULT_SCREEN_DPI)),
        this->m_RdpClientMode == RdpClientMode::BasicSession);
    if (this->m_RdpClientMode == RdpClientMode::BasicSession && this->m_RecommendedMainWindowControlHeight == 0)
        this->m_RecommendedZoomLevel = 100;

    int MainWindowControlScaledHeight = ::MulDiv(
        this->m_RecommendedMainWindowControlHeight,
        DpiValue,
        USER_DEFAULT_SCREEN_DPI);

    MARGINS Margins = {};
    Margins.cyTopHeight = MainWindowControlScaledHeight;
    ::DwmExtendFrameIntoClientArea(this->m_hWnd, &Margins);

    RECT RdpClientRect;
    winrt::check_bool(this->GetClientRect(&RdpClientRect));
    RdpClientRect.top += MainWindowControlScaledHeight;

    RdpClientRect.top = (std::min)(RdpClientRect.top, RdpClientRect.bottom);
    if (this->m_DisplayViewport.IsWindow())
    {
        this->m_DisplayViewport.SetWindowPos(
            nullptr,
            &RdpClientRect,
            SWP_NOZORDER | SWP_NOACTIVATE);
        this->LayoutDisplayViewport();
    }

    winrt::com_ptr<IDesktopWindowXamlSourceNative> XamlSourceNative =
        XamlSource.as<IDesktopWindowXamlSourceNative>();

    HWND XamlWindowHandle = nullptr;
    winrt::check_hresult(
        XamlSourceNative->get_WindowHandle(&XamlWindowHandle));
    ::SetWindowPos(
        XamlWindowHandle,
        nullptr,
        0,
        0,
        RdpClientRect.right - RdpClientRect.left,
        MainWindowControlScaledHeight,
        SWP_SHOWWINDOW);

    const CSize DisplayResolution(
        RdpClientRect.right - RdpClientRect.left,
        RdpClientRect.bottom - RdpClientRect.top);
    if (this->m_RecommendedDisplayResolution != DisplayResolution ||
        PreviousZoomLevel != this->m_RecommendedZoomLevel)
    {
        this->m_RecommendedDisplayResolution = DisplayResolution;
        // Wait until the viewport settles before replacing the remote surface.
        this->m_SyncDisplaySettingsCheckPoint = ::GetTickCount64() + 200;
    }

    // Basic sessions scale the retained remote image through SmartSizing.
    // Changing ZoomLevel here replaces the surface, which can lose the last
    // firmware frame when a guest has stopped producing video updates.
}

void NanaBox::MainWindow::OnSetFocus(
    ATL::CWindow wndOld)
{
    UNREFERENCED_PARAMETER(wndOld);

    if (this->m_RdpClientWindow.IsWindow()) this->m_RdpClientWindow.SetFocus();
}

void NanaBox::MainWindow::OnActivate(
    UINT nState,
    BOOL bMinimized,
    ATL::CWindow wndOther)
{
    UNREFERENCED_PARAMETER(wndOther);

    if (bMinimized || nState == WA_INACTIVE)
    {
        this->ReleaseConsolePointerClip();
        return;
    }

    if (this->m_RdpClientWindow.IsWindow()) this->m_RdpClientWindow.SetFocus();
}

void NanaBox::MainWindow::OnClose()
{
    if(!this->m_ConnectedRuntime&&this->m_VirtualMachineRunning&&this->HasVirtualPciTransition())
    {::ShowMessageDialog(this->m_hWnd,ConsoleUiText(L"VirtualPciOperationTitle", L"Virtual PCI operation in progress", L"正在执行虚拟 PCI 操作").c_str(),ConsoleUiText(L"VirtualPciClosePending", L"Settle the retained Virtual PCI operation, or explicitly force power off this runtime before closing.", L"请先处理尚未完成的虚拟 PCI 操作，或明确强制关闭此虚拟机后再关闭窗口。").c_str());return;}
    if (this->m_ConnectedRuntime) { this->DestroyWindow(); return; }
    if (!this->m_VirtualMachineRunning)
    {
        this->DestroyWindow();
        return;
    }

    HWND WindowHandle = ::CreateXamlDialog(this->m_hWnd);
    if (!WindowHandle)
    {
        return;
    }

    winrt::NanaBox::ExitConfirmationPage Window =
        winrt::make<winrt::NanaBox::implementation::ExitConfirmationPage>(
            WindowHandle);
    ::ShowXamlDialog(
        WindowHandle,
        480,
        320,
        winrt::get_abi(Window),
        this->m_hWnd);

    switch (Window.Status())
    {
    case winrt::NanaBox::ExitConfirmationStatus::Suspend:
    {
        try { this->SaveAndCloseVirtualMachine(); }
        catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
        break;
    }
    case winrt::NanaBox::ExitConfirmationStatus::PowerOff:
    {
        try
        {
            NanaBox::RequestVmStop(false, this->m_PowerTransitionPending,
                this->m_VirtualMachineRestarting, [&]() { this->ForcePowerOff(); });
            this->m_CloseAfterStop = true;
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
        this->UpdatePowerControls();
        break;
    }
    default:
        break;
    }
}

LRESULT NanaBox::MainWindow::OnForegroundShutdown(UINT, WPARAM, LPARAM parameter, BOOL&)
{
    auto data = reinterpret_cast<COPYDATASTRUCT const*>(parameter);
    if (!data || data->dwData != RuntimePresence::ShutdownMessage) return 0;
    HRESULT result = S_OK;
    try
    {
        if (!data->lpData || !data->cbData || data->cbData > 128 * 1024)
            throw winrt::hresult_invalid_argument();
        auto request = nlohmann::json::parse(static_cast<char const*>(data->lpData),
            static_cast<char const*>(data->lpData) + data->cbData);
        if (request.size() != 4 || request.at("Version") != 1 || request.at("Command") != "Shutdown")
            throw winrt::hresult_invalid_argument();
        auto path = winrt::to_hstring(request.at("ConfigurationPath").get<std::string>());
        if (this->m_ConnectedRuntime || request.at("RuntimeId").get<std::string>() != this->RuntimeId() ||
            ::_wcsicmp(path.c_str(), std::filesystem::absolute(this->m_ConfigurationFilePath).lexically_normal().c_str()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        if (!this->m_RuntimeStatusKnown || !this->m_VirtualMachineRunning || !this->m_VirtualMachine)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
        if (!::IsWindowEnabled(this->m_hWnd) || this->m_ConsoleClosing || this->IsPowerTransitionPending())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        NanaBox::RequestVmStop(false, this->m_PowerTransitionPending, this->m_VirtualMachineRestarting,
            [&]() { this->RequestShutdown(); });
    }
    catch (...) { result = Mile::WinRT::ToHResultError().code(); }
    try { this->UpdatePowerControls(); } catch (...) {}
    // One is the explicit acceptance token; zero means unsupported protocol.
    return SUCCEEDED(result) ? 1 : static_cast<LRESULT>(result);
}

bool NanaBox::MainWindow::CanOpenSerialTerminal(std::string const& pipe) const noexcept
{
    return !this->m_ConsoleClosing && this->m_RuntimeStatusKnown && this->m_VirtualMachineRunning &&
        !this->m_PowerTransitionPending && !pipe.empty();
}

void NanaBox::MainWindow::UpdatePowerControls()
{
    auto const& ports = this->m_Configuration.ComPorts;
    for (unsigned index = 0; index < 2; ++index)
    {
        auto& pipe = this->m_SerialPipes[index];
        if (pipe.empty()) continue;
        auto& terminal = this->m_SerialTerminals[index];
        // A stopped worker may omit its runtime-generated pipe until the next start.
        if (this->m_RuntimeStatusKnown && this->m_VirtualMachineRunning &&
            pipe != (index ? ports.ComPort2 : ports.ComPort1))
        {
            terminal.Close();
            pipe.clear();
        }
        else terminal.Pause(SerialRelayPowerPolicy::ShouldSuspend(
            this->m_RuntimeStatusKnown, this->m_VirtualMachineRunning,
            this->m_VirtualMachinePaused, this->m_PowerTransitionPending));
    }
    if (!this->m_MainWindowControl) return;
    auto Control = winrt::get_self<winrt::NanaBox::implementation::MainWindowControl>(this->m_MainWindowControl);
    bool Enabled = this->m_RuntimeStatusKnown && this->m_VirtualMachineRunning && !this->m_PowerTransitionPending;
    Control->SetToggleState(Control->PauseVirtualMachineButton(), this->m_VirtualMachinePaused);
    Control->SerialTerminalButton().IsEnabled(this->CanOpenSerialTerminal(ports.ComPort1));
    Control->SerialTerminal2Button().IsEnabled(this->CanOpenSerialTerminal(ports.ComPort2));
    Control->EnhancedSessionButton().IsEnabled(Enabled);
    Control->RedirectKeyboardNavigationButton().IsEnabled(Enabled);
    Control->PauseVirtualMachineButton().IsEnabled(Enabled);
    Control->RestartAction().IsEnabled(Enabled);
    // Recovery remains reachable after the manager closes during a pending save.
    Control->NativeCheckpointButton().IsEnabled(!this->m_VirtualMachineRestarting);
    Control->TypeClipboardTextButton().IsEnabled(Enabled && !this->m_VirtualMachinePaused && !this->m_ClipboardInput.valid());
    // Keep the power menu available while a graceful shutdown is pending.
    Control->PowerMenuButton().IsEnabled(this->m_RuntimeStatusKnown && (this->m_VirtualMachineRunning || this->m_RuntimeCanStart));
    Control->StartAction().IsEnabled(this->m_RuntimeStatusKnown && this->m_RuntimeCanStart);
    Control->ForceRestartAction().IsEnabled(this->m_RuntimeStatusKnown && this->m_VirtualMachineRunning);
    Control->PowerOffAction().IsEnabled(this->m_RuntimeStatusKnown && this->m_VirtualMachineRunning);
    Control->ShutdownAction().IsEnabled(Enabled);
    Control->SetNetworkAdapters(this->m_Configuration.NetworkAdapters, Enabled && !this->m_VirtualMachinePaused &&
        (!this->m_ConnectedRuntime || this->m_RuntimeNetworkIdentitySupported),
        [this, Adapters=this->m_Configuration.NetworkAdapters](size_t Index, bool Connected)
        {
            try
            {
                auto const& expected=Adapters.at(Index).EndpointId;
                if (this->m_ConnectedRuntime)
                { this->ConnectedRequest("SetNetworkConnection", {{"Index", Index}, {"Connected", Connected},
                    {"ExpectedEndpointId", expected}}); this->RefreshConnectedRuntime(); }
                else
                {
                    if(Index>=this->m_Configuration.NetworkAdapters.size()||
                        this->m_Configuration.NetworkAdapters[Index].EndpointId!=expected)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                            L"The network adapter list changed; reopen the network menu.");
                    this->SetNetworkAdapterConnected(Index, Connected);
                }
            }
            catch (...) { ::ShowErrorMessageDialog(this->m_hWnd, Mile::WinRT::ToHResultError()); }
            this->UpdatePowerControls();
        }, this->m_NetworkAdmissionSchemaMinor);
}

void NanaBox::MainWindow::SetVirtualMachinePaused(bool Paused)
{
    this->SetPaused(Paused);
}

void NanaBox::MainWindow::CleanupExitedVirtualMachine()
{
    if (this->m_ClipboardInputStop) this->m_ClipboardInputStop->store(true);
    this->KillTimer(NanaBox::MainWindowTimerEvents::MirroredNetworkStatus);
    this->ReleaseExitedResources();
}

LRESULT NanaBox::MainWindow::OnCheckpointWork(UINT,WPARAM,LPARAM,BOOL&)
{
    auto queue=this->m_CheckpointQueue;if(!queue)return 0;
    queue->Drain([this](nlohmann::json const& request)
    {
        if (this->m_ConnectedRuntime) return this->ConnectedRequest("NativeCheckpoint", {{"Request", request}});
        this->RequireNoVirtualPciTransition();
        if(this->m_VirtualMachineRestarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before checkpoint work.");
        auto generation=this->m_VirtualMachineGeneration;
        auto update=Mile::ScopeExitTaskHandler([this,generation]()
        {
            if(this->m_VirtualMachineRunning&&this->m_VirtualMachineGeneration!=generation)
            {
                // The capture resumes the same guest state under a new owned
                // runtime. Presentation must bind to that new runtime as well.
                try
                {
                    if(this->m_RdpNamedPipe){this->m_RdpNamedPipe->TerminateInstance();this->m_RdpNamedPipe=nullptr;}
                    if(this->m_RdpClient)this->RdpClientUninitialize();this->RdpClientInitialize();
                }
                catch(...){::ShowErrorMessageDialog(this->m_hWnd,Mile::WinRT::ToHResultError());}
            }
            this->UpdatePowerControls();
        });
        return this->ExecuteNativeCheckpointRequest(request,[window=this->m_hWnd](UINT_PTR value)
        {::PostMessageW(window,WM_APP+0x42,value,0);});
    });return 0;
}

LRESULT NanaBox::MainWindow::OnVirtualMachineExited(UINT, WPARAM Generation, LPARAM, BOOL&)
{
    if (Generation != this->m_VirtualMachineGeneration || !this->m_OwnsVmResources) return 0;
    if (this->m_ClipboardInputStop) this->m_ClipboardInputStop->store(true);
    this->KillTimer(NanaBox::MainWindowTimerEvents::MirroredNetworkStatus);
    if (!this->AcceptExit(Generation)) return 0;
    bool Restart = this->m_VirtualMachineRestarting;
    this->m_VirtualMachineRestarting = false;
    if (this->m_RdpClient) this->RdpClientUninitialize();
    this->SetConsoleState(L"ConsoleDisconnected");
    this->m_RuntimeCanStart = !this->m_OwnsVmResources && !this->m_CloseAfterStop;
    this->UpdatePowerControls();
    if (this->m_CloseAfterStop) this->PostMessageW(WM_CLOSE);
    else if (Restart && this->m_RuntimeCanStart) this->StartStoppedVirtualMachine();
    return 0;
}

void NanaBox::MainWindow::StartStoppedVirtualMachine()
{
    this->m_RuntimeCanStart = false;
    this->UpdatePowerControls();
    try
    {
        this->m_VirtualMachineNeverConnected = false;
        this->m_NeedRdpClientModeChange = false;
        this->InitializeVirtualMachine();
        this->RdpClientInitialize();
    }
    catch (...)
    {
        auto Error = Mile::WinRT::ToHResultError();
        this->m_RuntimeCanStart = !this->m_VirtualMachineRunning && !this->m_OwnsVmResources;
        ::ShowErrorMessageDialog(this->m_hWnd, Error);
    }
    this->UpdatePowerControls();
}

void NanaBox::MainWindow::SaveAndCloseVirtualMachine()
{
    try { this->SaveAndStop(); this->m_CloseAfterStop = true; }
    catch (...) { this->UpdatePowerControls(); throw; }
    this->UpdatePowerControls();
}

void NanaBox::MainWindow::OnDestroy()
{
    // Invalidate asynchronous transport callbacks before child controls and
    // XAML content begin teardown. Closing a console must leave its owner VM running.
    this->m_ConsoleClosing = true;
    this->ReleaseConsolePointerClip();
    this->m_RdpControlCallbacks.Revoke();
    for (auto& terminal : this->m_SerialTerminals) terminal.Close();
    try { this->RdpClientUninitialize(); }
    catch (...) { ::OutputDebugStringW(L"Console teardown failed.\n"); }
    this->KillTimer(NanaBox::MainWindowTimerEvents::SaveDisplayZoom);
    this->SaveDisplayZoomPreference();
    ++this->m_RdpConnectionEpoch;
    if(this->m_ProcessQueue)this->m_ProcessQueue->Close();
    if(this->m_CheckpointQueue)this->m_CheckpointQueue->Close();
    if (this->m_ClipboardInputStop) this->m_ClipboardInputStop->store(true);
    ++this->m_VirtualMachineGeneration;
    if (!this->m_ConnectedRuntime && this->m_VirtualMachineRunning && this->m_VirtualMachine)
    {
        try { this->m_VirtualMachine->Terminate(); this->m_VirtualMachineRunning = false; }
        catch (...) {}
    }
    if (!this->m_VirtualMachineRunning) this->CleanupExitedVirtualMachine();
    else this->m_MirroredNetworking.reset();
    this->m_Plan9MountManager.reset();
    if (this->m_VmMutex) { ::ReleaseMutex(this->m_VmMutex.get()); this->m_VmMutex.close(); }
    ::SetEvent(this->m_RecordingStop.get());
    ::SetEvent(this->m_ScreenshotStop.get());
    HANDLE Threads[2] = {};
    Threads[0] = this->m_RecordingThread.get();
    Threads[1] = this->m_ScreenshotThread.get();
    for (HANDLE Thread : Threads)
    {
        if (Thread)
        {
            while (::MsgWaitForMultipleObjects(
                1, &Thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
            {
                MSG Message;
                ::PeekMessageW(&Message, nullptr, 0, 0, PM_NOREMOVE);
            }
        }
    }
    // Just kill the process directly for reducing the Windows error reports.
    ::TerminateProcess(::GetCurrentProcess(), 0);
}

BOOL NanaBox::MainWindow::OnQueryEndSession(
    UINT nSource,
    UINT uLogOff)
{
    UNREFERENCED_PARAMETER(nSource);
    UNREFERENCED_PARAMETER(uLogOff);

    // Notify the OS to prevent shut down because shut down automatically
    // without exiting NanaBox may corrupt the user's virtual machine.
    return this->m_ConnectedRuntime || !this->m_VirtualMachineRunning ? TRUE : FALSE;
}

nlohmann::json NanaBox::MainWindow::ConnectedRequest(std::string const& Command, nlohmann::json Extra)
{
    Extra["Version"] = 1; Extra["Command"] = Command;
    Extra["ExpectedInstance"] = this->m_ConnectedInstance;
    auto response = RequestRuntimeControlFromOwner(this->m_ConfigurationFilePath, Extra,
        {this->m_ConnectedInstance.at("ProcessId").get<DWORD>(), this->m_ConnectedInstance.at("ProcessCreationTime").get<std::uint64_t>()},Command=="VirtualPci"?90000:30000);
    if (Command!="VirtualPci" && !response.value("Success", false)) throw winrt::hresult_error(
        static_cast<HRESULT>(response.value("HResult", static_cast<std::uint32_t>(E_FAIL))),
        NanaBox::RuntimeErrors::DisplayMessage(response));
    return response;
}

nlohmann::json NanaBox::MainWindow::FindConnectedService()
{
    auto inventory = DiscoverRuntimeServiceMachines();
    nlohmann::json found;
    for (auto const& service : inventory.at("Machines"))
    {
        auto selected = ::GetAbsolutePath(this->m_ConfigurationFilePath);
        auto snapshot = ::GetAbsolutePath(winrt::to_hstring(service.at("SnapshotPath").get<std::string>()).c_str());
        auto source = ::GetAbsolutePath(winrt::to_hstring(service.at("SourcePath").get<std::string>()).c_str());
        if (!WorkspaceHistory::SamePath(selected, snapshot) && !WorkspaceHistory::SamePath(selected, source)) continue;
        if (!this->m_ConnectedService.is_null() &&
            (service.at("Id") != this->m_ConnectedService.at("Id") ||
             service.at("Root") != this->m_ConnectedService.at("Root") ||
             service.at("ServiceName") != this->m_ConnectedService.at("ServiceName"))) continue;
        if (!found.is_null()) throw winrt::hresult_error(E_UNEXPECTED, L"Ambiguous runtime service registration.");
        found = service;
    }
    if (!found.is_null()) this->m_ConnectedService = found;
    return found;
}

void NanaBox::MainWindow::RefreshConnectedRuntime()
{
    nlohmann::json status;
    try
    {
        status = RequestRuntimeControlFromOwner(this->m_ConfigurationFilePath, {{"Version", 1}, {"Command", "Status"}},
            {this->m_ConnectedInstance.at("ProcessId").get<DWORD>(), this->m_ConnectedInstance.at("ProcessCreationTime").get<std::uint64_t>()}, 500);
    }
    catch (...)
    {
        this->m_RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(nullptr);
        this->m_RuntimeStatusKnown = false;
        this->m_RuntimeCanStart = false;
        auto service = this->FindConnectedService();
        if (!service.is_null() && service.at("State") == "Stopped" && service.value("PendingAction", std::string()).empty())
        {
            this->m_VirtualMachineRunning = false;
            this->m_VirtualMachinePaused = false;
            this->m_PowerTransitionPending = false;
            this->m_RuntimeStatusKnown = true;
            this->m_RuntimeCanStart = true;
            if (this->m_RdpClient) this->RdpClientUninitialize();
            this->SetConsoleState(L"ConsoleDisconnected");
            this->UpdatePowerControls();
            return;
        }
        // Only a verified registration may replace its exited worker. A status
        // request is read-only; validate its kernel and instance before binding.
        if (service.is_null()) throw;
        status = RequestRuntimeControl(this->m_ConfigurationFilePath, {{"Version", 1}, {"Command", "Status"}}, 500);
    }
    if (!status.value("Success", false)) throw winrt::hresult_error(E_FAIL, L"The runtime status is unavailable.");
    if (status.at("KernelId") != this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name))
        throw winrt::hresult_access_denied();
    this->m_RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(status.value("RuntimeBuildIdentity", nlohmann::json(nullptr)));
    this->m_ConnectedDynamicMemory = status.value("DynamicMemory", nlohmann::json(nullptr));
    this->m_ConnectedCacheReclaim = status.value("CacheReclaim", nlohmann::json(nullptr));
    if (!this->m_WindowTitle.empty()) this->SetWindowTextW((this->m_WindowTitle + L" · " + this->m_RuntimeBuildDiagnostic + L" · " + this->m_ConsoleState).c_str());
    auto state = status.at("State").get<std::string>();
    auto previous = this->m_VirtualMachineGuid;
    bool wasRunning = this->m_VirtualMachineRunning;
    auto previousOwner = this->m_ConnectedInstance;
    auto instance = RuntimeInstanceFromStatus(status);
    this->m_RuntimeStatusKnown = true;
    this->m_RuntimeCanStart = false;
    auto previousGeneration = this->m_VirtualMachineGeneration;
    this->m_VirtualMachineGeneration = status.at("Generation").get<UINT_PTR>();
    this->m_VirtualMachineRestarting = status.value("RestartPending", false);
    this->m_VirtualMachineRunning = state == "Running" || state == "Paused" || state == "Stopping";
    this->m_VirtualMachinePaused = state == "Paused";
    this->m_ActiveHcsSchemaMinor = status.value("ActiveHcsSchemaMinor", 1u);
    this->m_NetworkAdmissionSchemaMinor = status.value("NetworkAdmissionSchemaMinor", 0u);
    this->m_PowerTransitionPending = state == "Stopping";
    this->m_VirtualMachineGuid = status.value("RuntimeId", std::string());
    if (this->m_VirtualMachineRunning) this->m_ConnectedInstance = std::move(instance);
    this->m_RuntimeNetworkIdentitySupported=status.value("SupportsNetworkEndpointIdentity",false);
    std::vector<NetworkAdapterConfiguration> adapters;
    for (auto const& item : status.at("NetworkAdapters"))
    {
        if(item.at("Index").get<std::size_t>()!=adapters.size())
            throw winrt::hresult_invalid_argument(L"Invalid runtime network adapter order.");
        auto endpoint=item.at("EndpointId").get<std::string>();
        auto previousAdapter=std::find_if(this->m_Configuration.NetworkAdapters.begin(),this->m_Configuration.NetworkAdapters.end(),
            [&](auto const& value){return value.EndpointId==endpoint;});
        NetworkAdapterConfiguration adapter;
        if(previousAdapter!=this->m_Configuration.NetworkAdapters.end())adapter=*previousAdapter;
        adapter.EndpointId=endpoint;
        adapter.Name=item.value("Name",std::string());
        adapter.NetworkId=item.value("NetworkId",std::string());
        adapter.MacAddress=item.value("MacAddress",std::string());
        adapter.MacAddressMode=item.value("MacAddressMode",std::string());
        adapter.Connected=item.at("Connected").get<bool>();
        adapter.RetainDisconnectedDevice=item.value("RetainDisconnectedDevice",false);
        adapter.PortSettings.Configured=item.value("PortSettingsConfigured",true);
        adapters.push_back(std::move(adapter));
    }
    this->m_Configuration.NetworkAdapters=std::move(adapters);
    this->m_Configuration.ComPorts.ComPort1 = status.value("ComPort1", this->m_Configuration.ComPorts.ComPort1);
    this->m_Configuration.ComPorts.ComPort2 = status.value("ComPort2", this->m_Configuration.ComPorts.ComPort2);
    bool runtimeChanged = previous != this->m_VirtualMachineGuid || previousGeneration != this->m_VirtualMachineGeneration ||
        previousOwner != this->m_ConnectedInstance || wasRunning != this->m_VirtualMachineRunning;
    // Despite its historical name, this flag is true after a successful login.
    // Keep it across retries in one runtime epoch; a new owner/start gets a new
    // chance to connect even if the preceding epoch had an established session.
    if (runtimeChanged) this->m_VirtualMachineNeverConnected = false;
    this->UpdatePowerControls();
    if (runtimeChanged ||
        (this->m_VirtualMachineRunning && (!this->m_RdpClient || this->m_RdpReconnectPending)))
    {
        this->m_RdpReconnectPending = this->m_VirtualMachineRunning;
        if (this->m_ClipboardInputStop) this->m_ClipboardInputStop->store(true);
        if (this->m_PlatformContext)
        {
            if (this->m_RdpClient) this->RdpClientUninitialize();
            if (!this->m_VirtualMachineRunning) this->SetConsoleState(L"ConsoleDisconnected");
            this->m_RdpReconnectPending = false;
            this->m_NeedRdpClientModeChange = false;
            if (this->m_VirtualMachineRunning)
            {
                try { this->RdpClientInitialize(); }
                catch (...) { this->m_RdpReconnectPending = true; throw; }
            }
        }
    }
}

void NanaBox::MainWindow::InitializeVirtualMachine()
{
    HWND WindowHandle = this->m_hWnd;
    if (this->m_ConnectedRuntime)
    {
        auto service = this->FindConnectedService();
        nlohmann::json status;
        if (!service.is_null())
        {
            // The protected registration maps either launch path to the exact
            // worker snapshot. Retain its authenticated owner before connecting.
            if (!service.value("StateVerified", false) || !service.contains("RuntimeInstance") ||
                !service.value("PendingAction", std::string()).empty())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY), L"The selected managed runtime is not ready to connect.");
            this->m_ConfigurationFilePath = winrt::to_hstring(service.at("SnapshotPath").get<std::string>()).c_str();
            this->m_Configuration = DeserializeConfiguration(RuntimeStorage::ReadProtectedText(
                std::filesystem::path(this->m_ConfigurationFilePath), 16 * 1024 * 1024));
            auto const& instance = service.at("RuntimeInstance");
            status = RequestRuntimeControlFromOwner(this->m_ConfigurationFilePath,
                {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", instance}},
                {instance.at("ProcessId").get<DWORD>(), instance.at("ProcessCreationTime").get<std::uint64_t>()}, 500);
        }
        else
        {
            this->m_Configuration = DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath));
            status = RequestRuntimeControl(this->m_ConfigurationFilePath, {{"Version", 1}, {"Command", "Status"}}, 3000);
        }
        if (!service.is_null() && status.value("Success", false) &&
            status.at("KernelId") != this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name))
            throw winrt::hresult_access_denied();
        if (!status.value("Success", false) || (status.value("State", std::string()) != "Running" && status.value("State", std::string()) != "Paused"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY), L"The selected virtual machine is not ready to connect.");
        this->m_ConnectedInstance = RuntimeInstanceFromStatus(status);
        this->RefreshConnectedRuntime();
        this->SetTimer(4, 2000);
    }
    else
    {
        this->m_Presence.SetOwnerWindow(WindowHandle);
        this->Start([WindowHandle](UINT_PTR Generation)
        {
            ::PostMessageW(WindowHandle, WM_APP + 0x42, Generation, 0);
        });
    }
    if (this->m_Configuration.MirroredNetworking)
        this->SetTimer(NanaBox::MainWindowTimerEvents::MirroredNetworkStatus, 1500);
    this->m_WindowTitle = Mile::ToWideString(
        CP_UTF8,
        Mile::FormatString(
            "%s - HCSBox",
            this->m_Configuration.Name.c_str()));
    if (!this->m_ConnectedRuntime) this->m_RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(::NanaBox::RuntimeBuild::Current());
    this->SetWindowTextW((this->m_WindowTitle + L" · " + this->m_RuntimeBuildDiagnostic).c_str());
    this->UpdatePowerControls();
}

void NanaBox::MainWindow::TryReloadVirtualMachine()
{
    if (this->m_ConnectedRuntime)
    {
        this->ConnectedRequest("Reload");
        this->m_Configuration = DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath));
        this->RefreshConnectedRuntime(); return;
    }
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    std::wstring Errors;
    auto Report = [&](std::wstring const& Setting)
    {
        auto Error = Mile::WinRT::ToHResultError();
        Errors += Setting + L": " + Error.message().c_str() + L"\n";
    };
    std::string ConfigurationFileContent =
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);

    NanaBox::VirtualMachineConfiguration Configuration =
        NanaBox::DeserializeConfiguration(ConfigurationFileContent);

    this->ApplyDeviceConfiguration(Configuration, Errors);
    this->UpdatePowerControls();

    try
    {
        // Validate changes with a temporary client; the connected client cannot
        // apply them until reinitialized after disconnection.
        winrt::com_ptr<NanaBox::RdpClient> TemporaryRdpClient =
            winrt::make_self<NanaBox::RdpClient>();

        try
        {
            NanaBox::RemoteDesktopUpdateKeyboardConfiguration(
                TemporaryRdpClient,
                Configuration.Keyboard);
            this->m_Configuration.Keyboard =
                Configuration.Keyboard;
            this->m_RedirectKeyboardNavigation =
                Configuration.Keyboard.RedirectKeyCombinations;
        }
        catch (...)
        {
            Report(ConsoleUiText(L"KeyboardSettingsStage", L"Keyboard settings", L"键盘设置").c_str());
        }

        try
        {
            NanaBox::RemoteDesktopUpdateEnhancedSessionConfiguration(
                TemporaryRdpClient,
                Configuration.EnhancedSession);
            this->m_Configuration.EnhancedSession =
                Configuration.EnhancedSession;
        }
        catch (...)
        {
            Report(ConsoleUiText(L"EnhancedSessionSettingsStage", L"Enhanced session settings", L"增强会话设置").c_str());
        }
    }
    catch (...)
    {
        Report(ConsoleUiText(L"RdpClientInitializationStage", L"RDP client initialization", L"远程桌面客户端初始化").c_str());
    }

    {
        auto& Video = this->m_Configuration.VideoMonitor;
        Video.DisableBasicSessionDpiScaling = Configuration.VideoMonitor.DisableBasicSessionDpiScaling;
        Video.EnableDpiScalingValueOverride = Configuration.VideoMonitor.EnableDpiScalingValueOverride;
        Video.OverriddenDpiScalingValue = Configuration.VideoMonitor.OverriddenDpiScalingValue;
        Video.EnableContentResizing = Configuration.VideoMonitor.EnableContentResizing;
        Video.ShowFullScreenModeConnectionBar = Configuration.VideoMonitor.ShowFullScreenModeConnectionBar;
    }

    auto ActualContent = NanaBox::SerializeConfiguration(this->m_Configuration);
    {
        NanaBox::CheckpointArtifactStore::Guard publication;
        NanaBox::RequireCheckpointConfigurationPublication(this->m_ConfigurationFilePath,this->m_Configuration,NanaBox::CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, ActualContent, &ConfigurationFileContent);
    }
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + ActualContent;

    this->m_NeedRdpClientModeChange = true;
    if (this->m_RdpClient)
    {
        try { this->m_RdpClient->Disconnect(); }
        catch (...) { Report(ConsoleUiText(L"ReconnectRemoteDesktopStage", L"Reconnect remote desktop", L"重新连接远程桌面").c_str()); }
    }
    if (!Errors.empty())
        throw winrt::hresult_error(E_FAIL, winrt::hstring(Errors));
}

void NanaBox::MainWindow::RdpClientOnRemoteDesktopSizeChange(
    _In_ LONG Width,
    _In_ LONG Height)
{
    if (this->m_ConsoleClosing || !ValidConsoleFramebuffer(Width, Height)) return;
    // Guest pixel dimensions are independent of the local viewport. Do not
    // resize the outer window in response to client-side magnification.
    this->m_DisplayResolution = CSize(Width, Height);
    if (this->m_RdpClientMode == RdpClientMode::BasicSession)
    {
        auto& Probe = this->m_ClassicResolutionProbe;
        const auto PolicyChanged = Probe.SetResizeAllowed(this->m_Configuration.VideoMonitor.EnableContentResizing);
        const auto PreviousRetry = Probe.RetryRequired();
        const auto Confirmed = Probe.Observe(Width, Height, ::GetTickCount64());
        if (Confirmed) this->RememberClassicResolutionRetry(PreviousRetry);
        if (Confirmed || PolicyChanged) this->UpdateDisplayZoomControl();
    }
    this->LayoutDisplayViewport();
}

void NanaBox::MainWindow::SetConsoleState(wchar_t const* Key)
{
    bool chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    auto fallback = !wcscmp(Key, L"ConsoleConnected") ? (chinese ? L"控制台已连接" : L"Console connected") :
        !wcscmp(Key, L"ConsoleConnecting") ? (chinese ? L"正在连接控制台" : L"Connecting console") :
        (chinese ? L"控制台已断开" : L"Console disconnected");
    this->m_ConsoleState = ::NanaBox::GetAppLocalizedString((std::wstring(L"MainWindow/") + Key).c_str(), fallback).c_str();
    this->SetWindowTextW((this->m_WindowTitle + L" · " + this->m_RuntimeBuildDiagnostic + L" · " + this->m_ConsoleState).c_str());
}

void NanaBox::MainWindow::RdpClientOnConnectorFailure(HRESULT Error)
{
    if (Error == this->m_LastConnectorFailure) return;
    this->m_LastConnectorFailure = Error;
    RecordConsoleEvent(EVENTLOG_ERROR_TYPE, Mile::FormatWideString(L"Console transport failed; process %lu; HRESULT 0x%08lX",
        ::GetCurrentProcessId(), Error));
}

void NanaBox::MainWindow::RdpClientOnLoginComplete()
{
    if (this->m_RdpClientMode == RdpClientMode::BasicSession)
    {
        this->m_ClassicResolutionProbe.Login(::GetTickCount64());
        this->UpdateDisplayZoomControl();
    }
    this->SetConsoleState(L"ConsoleConnected");
    this->m_RdpReconnectPending = false;
    this->m_LastConnectorFailure = S_OK;
    RecordConsoleEvent(EVENTLOG_INFORMATION_TYPE, L"Console connected; process " + std::to_wstring(::GetCurrentProcessId()) +
        L"; runtime " + std::wstring(winrt::to_hstring(this->m_VirtualMachineGuid).c_str()));
    this->m_VirtualMachineNeverConnected = true;
    if (this->m_RdpClientMode == RdpClientMode::EnhancedSession)
    {
        this->m_RdpClientMode = RdpClientMode::EnhancedVideoSyncedSession;
        if (!this->m_ManualDisplayZoom) this->m_DisplayResolution = CSize();
    }

    using MainWindowControlImplementation =
        winrt::NanaBox::implementation::MainWindowControl;
    MainWindowControlImplementation* Control =
        winrt::get_self<MainWindowControlImplementation>(
            this->m_MainWindowControl);
    Control->SetToggleState(Control->EnhancedSessionButton(),
        this->m_RdpClientMode != RdpClientMode::BasicSession);
    Control->SetToggleState(Control->RedirectKeyboardNavigationButton(),
        this->m_RedirectKeyboardNavigation);
}

void NanaBox::MainWindow::RdpClientOnDisconnected(
    _In_ LONG DisconnectReason)
{
    this->ReleaseConsolePointerClip();
    this->m_ClassicResolutionProbe.ResetConnection();
    if (this->m_ConsoleClosing) return;
    ++this->m_RdpConnectionEpoch;
    if (this->m_RdpClientMode == RdpClientMode::BasicSession) this->UpdateDisplayZoomControl();
    this->SetConsoleState(L"ConsoleDisconnected");

    auto connector=std::move(this->m_RdpNamedPipe);
    if (connector) connector->TerminateInstance();

    if (this->m_RdpClientMode == RdpClientMode::EnhancedVideoSyncedSession)
    {
        this->m_RdpClientMode = RdpClientMode::EnhancedSession;
    }

    if (this->m_ConnectedRuntime)
    {
        // Read the extended reason while the disconnected control still exists.
        // If it cannot be read, fail closed rather than reclaim another session.
        long extendedReason = -1;
        try
        {
            if (this->m_RdpClient)
                extendedReason = static_cast<long>(this->m_RdpClient->ExtendedDisconnectReason());
        }
        catch (...) {}
        this->m_RdpReconnectPending = ShouldRetryConsoleDisconnect(
            DisconnectReason, extendedReason, this->m_VirtualMachineRunning,
            this->m_PowerTransitionPending, this->m_NeedRdpClientModeChange);
        return;
    }

    if (this->m_VirtualMachineRunning && !this->m_PowerTransitionPending)
    {
        // I have not found the actual meaning of DisconnectReason even in the
        // reverse engineering view of mstscax.dll. The only thing I know is that
        // it will return the internal error description string when using the
        // GetErrorDescription method of the RDP client.
        if (DisconnectReason == 4 && !this->m_VirtualMachineNeverConnected)
        {
            if (!this->m_VmmsCertificateCreationAttempted)
            {
                this->m_VmmsCertificateCreationAttempted = true;
                if (::CreateVmmsCertificate())
                {
                    try
                    {
                        this->RdpClientConnect();
                        return;
                    }
                    catch (...)
                    {

                    }
                }
            }

            ::ShowMessageDialog(
                nullptr,
                ::NanaBox::GetAppLocalizedString(
                    L"Messages/VirtualMachineConnectionFailedInstructionText"),
                ::NanaBox::GetAppLocalizedString(
                    L"Messages/VirtualMachineConnectionFailedContentText"));

            if (!this->m_ConnectedRuntime && this->m_VirtualMachine) this->m_VirtualMachine->Terminate();
        }
        else if (this->m_NeedRdpClientModeChange)
        {
            try
            {
                this->RdpClientUninitialize();
                this->RdpClientInitialize();

                // Ensure the UI layout will be refreshed via sending WM_SIZE
                // message directly. It's OK because we don't use wParam and
                // lParam in WM_SIZE message.
                this->SendMessageW(WM_SIZE);
            }
            catch (...)
            {

            }

            this->m_NeedRdpClientModeChange = false;
        }
        else
        {
            try
            {
                this->RdpClientConnect();
            }
            catch (...)
            {

            }
        }
    }
}

void NanaBox::MainWindow::RdpClientOnRequestGoFullScreen()
{
    HMONITOR MonitorHandle = ::MonitorFromWindow(
        this->m_hWnd,
        MONITOR_DEFAULTTONULL);
    winrt::check_pointer(MonitorHandle);
    MONITORINFOEX MonitorInfo;
    MonitorInfo.cbSize = sizeof(MONITORINFOEX);
    winrt::check_bool(::GetMonitorInfoW(
        MonitorHandle,
        &MonitorInfo));
    DEVMODE DevMode;
    DevMode.dmSize = sizeof(DEVMODE);
    winrt::check_bool(::EnumDisplaySettingsW(
        MonitorInfo.szDevice,
        ENUM_CURRENT_SETTINGS,
        &DevMode));

    winrt::check_bool(this->GetWindowRect(
        &this->m_RememberedMainWindowRect));
    this->m_RememberedMainWindowStyle =
        this->GetWindowLongPtrW(GWL_STYLE);

    RECT FullScreenRect;
    FullScreenRect.left = 0;
    FullScreenRect.top = 0;
    FullScreenRect.right = DevMode.dmPelsWidth;
    FullScreenRect.bottom = DevMode.dmPelsHeight;

    // Resize RDP client window and hide the XAML control window by calculating
    // in OnSize method automatically.
    this->m_RecommendedMainWindowControlHeight = 0;

    this->SetWindowLongPtrW(
        GWL_STYLE,
        WS_VISIBLE | WS_POPUP);
    // SetWindowPos will send WM_SIZE, RDP Zooming will be re-enabled in Basic
    // Session Mode.
    this->SetWindowPos(
        HWND_TOP,
        &FullScreenRect,
        SWP_FRAMECHANGED | SWP_NOACTIVATE);
}

void NanaBox::MainWindow::RdpClientOnRequestLeaveFullScreen()
{
    this->m_RecommendedMainWindowControlHeight =
        this->m_MainWindowControlHeight;
    this->SetWindowLongPtrW(
        GWL_STYLE,
        this->m_RememberedMainWindowStyle);
    this->SetWindowPos(
        nullptr,
        &this->m_RememberedMainWindowRect,
        SWP_NOACTIVATE);
}

void NanaBox::MainWindow::RdpClientOnRequestContainerMinimize()
{
    this->ShowWindow(SW_MINIMIZE);
}

void NanaBox::MainWindow::RdpClientOnConfirmClose(
    _Out_ VARIANT_BOOL* pfAllowClose)
{
    // Set it FALSE because we don't want to close the connection before making
    // decisions in the close confirmation dialog.
    *pfAllowClose = VARIANT_FALSE;
    this->PostMessageW(WM_CLOSE);
}

namespace
{
    std::optional<NanaBox::ConsolePointer::ScreenRect> ClientScreenArea(HWND Window) noexcept
    {
        RECT Area{};
        if (!::IsWindowVisible(Window) || !::GetClientRect(Window, &Area)) return {};
        // Zero is also a valid displacement when a client starts at screen origin.
        ::SetLastError(ERROR_SUCCESS);
        if (!::MapWindowPoints(Window, nullptr, reinterpret_cast<POINT*>(&Area), 2) &&
            ::GetLastError() != ERROR_SUCCESS) return {};
        return NanaBox::ConsolePointer::ScreenRect{Area.left, Area.top, Area.right, Area.bottom};
    }

    std::optional<NanaBox::ConsolePointer::ScreenRect> CurrentPointerClip() noexcept
    {
        RECT Area{};
        if (!::GetClipCursor(&Area)) return {};
        return NanaBox::ConsolePointer::ScreenRect{Area.left, Area.top, Area.right, Area.bottom};
    }
}

void NanaBox::MainWindow::RefreshConsolePointerClip(bool Acquire) noexcept
{
    auto& Lease = this->m_ConsolePointerClip;
    if (!Lease.Active() && !Acquire) return;
    if (this->m_ConsoleClosing || this->IsIconic() || !::IsWindowEnabled(this->m_hWnd) ||
        ::GetForegroundWindow() != this->m_hWnd)
    {
        this->ReleaseConsolePointerClip();
        return;
    }

    auto Image = ClientScreenArea(this->m_RdpClientWindow);
    auto Viewport = ClientScreenArea(this->m_DisplayViewport);
    const long Left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
    const long Top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    auto Clip = Image && Viewport ? ConsolePointer::VisibleClip(*Image, *Viewport,
        {Left, Top, Left + ::GetSystemMetrics(SM_CXVIRTUALSCREEN),
            Top + ::GetSystemMetrics(SM_CYVIRTUALSCREEN)}) : std::nullopt;
    if (!Clip)
    {
        this->ReleaseConsolePointerClip();
        return;
    }

    if (Lease.Active())
    {
        auto Actual = CurrentPointerClip();
        if (!Actual) return;
        if (!Lease.Matches(Actual))
        {
            Lease.Forget();
            return;
        }
        if (Lease.Matches(Clip)) return;
    }
    RECT Area{Clip->Left, Clip->Top, Clip->Right, Clip->Bottom};
    if (::ClipCursor(&Area)) Lease.Record(*Clip);
    else this->ReleaseConsolePointerClip();
}

void NanaBox::MainWindow::ReleaseConsolePointerClip() noexcept
{
    if (this->m_ConsolePointerClip.Active())
        this->m_ConsolePointerClip.ReleaseIfOwned(CurrentPointerClip(), [] { return ::ClipCursor(nullptr) != FALSE; });
}

LRESULT NanaBox::MainWindow::OnConsolePointerMessage(UINT Message, WPARAM, LPARAM, BOOL& Handled)
{
    if (Message == WM_MOVE) this->RefreshConsolePointerClip();
    else this->ReleaseConsolePointerClip();
    Handled = FALSE; // Keep the normal move and cancel-mode processing.
    return 0;
}

void NanaBox::MainWindow::RdpClientOnFocusReleased(
    _In_ INT Direction)
{
    UNREFERENCED_PARAMETER(Direction);
    if (this->m_ConsolePointerClip.Active())
    {
        this->ReleaseConsolePointerClip();
        return;
    }
    auto Client = this->m_RdpClient;
    const auto Epoch = this->m_RdpConnectionEpoch;
    try
    {
        if (Client && Client->Connected() == 1 && Epoch == this->m_RdpConnectionEpoch)
            this->RefreshConsolePointerClip(true);
    }
    catch (...) {}
}

void NanaBox::MainWindow::RdpClientInitialize()
{
    if (this->m_RdpClientMode == RdpClientMode::EnhancedVideoSyncedSession)
        this->m_RdpClientMode = RdpClientMode::EnhancedSession;
    auto lease = this->m_RdpControlCallbacks.Replace();
    this->m_RdpClient = winrt::make_self<NanaBox::RdpClient>();

    this->m_RdpClient->EnableEventsDispatcher();

    if (!this->m_DisplayViewport.IsWindow())
    {
        winrt::check_pointer(this->m_DisplayViewport.Create(L"Static", this->m_hWnd,
            this->m_DisplayViewport.rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_HSCROLL | WS_VSCROLL));
        winrt::check_bool(::SetWindowSubclass(this->m_DisplayViewport, DisplayViewportSubclass, 1,
            reinterpret_cast<DWORD_PTR>(this)));
    }

    winrt::check_pointer(this->m_RdpClientWindow.Create(
        _T(SYSTEM_ATL_AX_WINDOW_CLASS_NAME),
        this->m_DisplayViewport,
        this->m_RdpClientWindow.rcDefault,
        nullptr,
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN));

    winrt::check_hresult(::SystemAtlAxAttachControl(
        this->m_RdpClient->RawControl().get(),
        this->m_RdpClientWindow.m_hWnd,
        nullptr));

    this->m_RdpClient->ConnectionBarText(this->m_WindowTitle.c_str());
    this->m_RdpClient->DisplayConnectionBar(this->m_Configuration.VideoMonitor.ShowFullScreenModeConnectionBar);
    if (this->m_RdpClientMode == RdpClientMode::BasicSession)
    {
        // Select client-side fitting before receiving the first frame. Basic
        // video may retain a static firmware image indefinitely: no connected
        // resize/full-screen path may reset it by writing ZoomLevel. The two
        // scaling mechanisms are mutually exclusive in the ActiveX control.
        this->m_RdpClient->SmartSizing(true);
    }
    else if (this->m_RdpClientMode == RdpClientMode::EnhancedSession)
        this->m_RdpClient->SmartSizing(this->m_ManualDisplayZoom || !this->m_Configuration.VideoMonitor.EnableContentResizing);

    this->m_DisplayZoomCanEnlarge = false;
    try
    {
        VARIANT EnableZoom{};
        EnableZoom.vt = VT_BOOL;
        EnableZoom.boolVal = VARIANT_TRUE;
        this->m_RdpClient->Property(L"EnableZoom", EnableZoom);
        this->m_DisplayZoomCanEnlarge = true;
    }
    catch (...)
    {
        // Older controls can still shrink. Cap the effective view, not this
        // VM's saved zoom preference. Never fall back to ZoomLevel.
    }
    this->UpdateDisplayZoomControl();

    this->m_RdpClient->EnableAutoReconnect(false);
    this->m_RdpClient->RelativeMouseMode(true);

    this->m_RdpClient->AuthenticationLevel(0);
    this->m_RdpClient->EnableCredSspSupport(false);
    this->m_RdpClient->NegotiateSecurityLayer(true);

    NanaBox::RemoteDesktopUpdateKeyboardConfiguration(
        this->m_RdpClient,
        this->m_Configuration.Keyboard);

    try
    {
        this->m_RdpClient->KeyboardHookMode(
            this->m_RedirectKeyboardNavigation ? 1 : 2);
    }
    catch (...)
    {
        this->m_RedirectKeyboardNavigation =
            (this->m_RdpClient->KeyboardHookMode() == 1);
    }

    NanaBox::RemoteDesktopUpdateEnhancedSessionConfiguration(
        this->m_RdpClient,
        this->m_Configuration.EnhancedSession);

    this->m_RdpClient->ContainerHandledFullScreen(true);

    try
    {
        VARIANT Value;
        Value.vt = VT_BOOL;
        Value.boolVal = VARIANT_TRUE;
        this->m_RdpClient->Property(L"AllowAxToContainerEvents", Value);
    }
    catch (...)
    {

    }

    this->m_RdpClient->PerformanceFlags(
        TS_PERF_ENABLE_ENHANCED_GRAPHICS |
        TS_PERF_ENABLE_FONT_SMOOTHING |
        TS_PERF_ENABLE_DESKTOP_COMPOSITION);

    try
    {
        VARIANT Value;
        Value.vt = VT_BOOL;
        // The basic console can retain a static firmware frame without a
        // guest display driver. Avoid negotiating the hardware presenter in
        // this compatibility path; enhanced sessions keep acceleration.
        Value.boolVal = this->m_RdpClientMode == RdpClientMode::BasicSession
            ? VARIANT_FALSE : VARIANT_TRUE;
        this->m_RdpClient->Property(L"EnableHardwareMode", Value);
    }
    catch (...)
    {

    }

    try
    {
        VARIANT Value;
        Value.vt = VT_BOOL;
        // Basic console fitting must retain a client-owned image even when
        // the guest produces no further frames. Avoid the loopback shared
        // framebuffer path; enhanced sessions retain their existing behavior.
        Value.boolVal = this->m_RdpClientMode == RdpClientMode::BasicSession
            ? VARIANT_FALSE : VARIANT_TRUE;
        this->m_RdpClient->Property(L"EnableFrameBufferRedirection", Value);
    }
    catch (...)
    {

    }

    try
    {
        VARIANT Value;
        Value.vt = VT_BOOL;
        Value.boolVal = VARIANT_TRUE;
        this->m_RdpClient->Property(L"AllowRelativeMouseMode", Value);
    }
    catch (...)
    {

    }

    this->m_RdpClient->GrabFocusOnConnect(false);

    this->m_RdpClient->AllowPromptingForCredentials(false);

    this->m_RdpClient->OnRemoteDesktopSizeChange.add([this, lease](LONG width, LONG height)
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnRemoteDesktopSizeChange(width, height); });
    });
    this->m_RdpClient->OnLoginComplete.add([this, lease]()
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnLoginComplete(); });
    });
    this->m_RdpClient->OnDisconnected.add([this, lease](LONG reason)
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnDisconnected(reason); });
    });
    this->m_RdpClient->OnRequestGoFullScreen.add([this, lease]()
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnRequestGoFullScreen(); });
    });
    this->m_RdpClient->OnRequestLeaveFullScreen.add([this, lease]()
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnRequestLeaveFullScreen(); });
    });
    this->m_RdpClient->OnRequestContainerMinimize.add([this, lease]()
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnRequestContainerMinimize(); });
    });
    this->m_RdpClient->OnConfirmClose.add([this, lease](VARIANT_BOOL* allowClose)
    {
        if (!allowClose) return;
        if (!ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnConfirmClose(allowClose); }))
            *allowClose = VARIANT_FALSE;
    });
    this->m_RdpClient->OnFocusReleased.add([this, lease](INT direction)
    {
        ConsoleControlCallbackGate::Dispatch(lease, [&] { this->RdpClientOnFocusReleased(direction); });
    });

    this->SetTimer(
        NanaBox::MainWindowTimerEvents::SyncDisplaySettings,
        200);

    this->m_RdpClient->MinInputSendInterval(20);

    if (this->m_RdpClientMode == RdpClientMode::EnhancedSession)
    {
        const auto& Video = this->m_Configuration.VideoMonitor;
        this->m_RdpClient->DesktopWidth(Video.EnableContentResizing && this->m_RecommendedDisplayResolution.cx >= 200
            ? this->m_RecommendedDisplayResolution.cx : Video.HorizontalResolution);
        this->m_RdpClient->DesktopHeight(Video.EnableContentResizing && this->m_RecommendedDisplayResolution.cy >= 200
            ? this->m_RecommendedDisplayResolution.cy : Video.VerticalResolution);

        try
        {
            VARIANT Value;
            Value.vt = VT_UI4;
            Value.uintVal = NanaBox::EffectiveDisplayScale(Video,
                static_cast<std::uint32_t>(::MulDiv(100, ::GetDpiForWindow(this->m_hWnd), USER_DEFAULT_SCREEN_DPI)), false);
            this->m_RdpClient->Property(L"DesktopScaleFactor", Value);
        }
        catch (...)
        {

        }

        try
        {
            VARIANT Value;
            Value.vt = VT_UI4;
            Value.uintVal = 100;
            this->m_RdpClient->Property(L"DeviceScaleFactor", Value);
        }
        catch (...)
        {

        }
    }

    this->m_RdpClient->MarkRdpSettingsSecure(true);

    if (this->m_RdpClientMode != RdpClientMode::BasicSession) this->SendMessageW(WM_SIZE);
    this->RdpClientConnect();
}

void NanaBox::MainWindow::RdpClientUninitialize()
{
    this->ReleaseConsolePointerClip();
    this->m_RdpControlCallbacks.Revoke();
    ++this->m_RdpConnectionEpoch;
    auto connector=std::move(this->m_RdpNamedPipe);
    if (connector) connector->TerminateInstance();
    this->m_RdpNamedPipeCallbacks = nullptr;
    this->KillTimer(
        NanaBox::MainWindowTimerEvents::SyncDisplaySettings);
    if (this->m_RdpClient) this->m_RdpClient->DisableEventsDispatcher();
    if (this->m_RdpClientWindow.IsWindow()) this->m_RdpClientWindow.DestroyWindow();
    this->m_RdpClient = nullptr;
    if (!this->m_ConsoleClosing && this->m_RecommendedMainWindowControlHeight == 0)
        this->RdpClientOnRequestLeaveFullScreen();
}

void NanaBox::MainWindow::RdpClientConnect()
{
    this->m_ClassicResolutionProbe.ResetConnection();
    ++this->m_RdpConnectionEpoch;
    if (this->m_RdpClientMode == RdpClientMode::BasicSession)
    {
        // Do not present the next frame using dimensions or pan from an old
        // connection. Until actual readback, use only the VM's configured size.
        auto const& Video = this->m_Configuration.VideoMonitor;
        const auto Frame = FirstClassicFramebuffer(Video.HorizontalResolution, Video.VerticalResolution);
        this->m_DisplayResolution = CSize(Frame.Width, Frame.Height);
        this->m_DisplayScrollX = this->m_DisplayScrollY = 0;
        this->UpdateDisplayZoomControl();
        // Lay out the child with fresh fallback metrics before transport can deliver video.
        this->SendMessageW(WM_SIZE);
    }
    this->m_RdpNamedPipeCallbacks.attach(
        new NanaBox::RdpNamedPipeCallbacks(this, this->m_RdpConnectionEpoch));
    this->SetConsoleState(L"ConsoleConnecting");
    winrt::check_hresult(::RDPBASE_CreateInstance(
        this->m_PlatformContext.get(),
        CLSID_RDPENCNamedPipeDirectConnector,
        IID_IRDPENCNamedPipeDirectConnector,
        this->m_RdpNamedPipe.put_void()));
    winrt::check_hresult(this->m_RdpNamedPipe->InitializeInstance(
        this->m_RdpNamedPipeCallbacks.get()));
    winrt::check_hresult(this->m_RdpNamedPipe->StartConnect(
        Mile::ToWideString(
            CP_UTF8,
            Mile::FormatString(
                this->m_RdpClientMode == RdpClientMode::EnhancedSession
                ? "\\\\.\\pipe\\%s.EnhancedSession"
                : "\\\\.\\pipe\\%s.BasicSession",
                this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name).c_str())).c_str()));
}

NanaBox::RdpNamedPipeCallbacks::RdpNamedPipeCallbacks(
    _In_ MainWindow* Instance, std::uint64_t Epoch)
    : m_Instance(Instance), m_Epoch(Epoch)
{

}

void STDMETHODCALLTYPE NanaBox::RdpNamedPipeCallbacks::OnConnectionCompleted(
    _In_ IUnknown* pNetStream)
{
    if (this->m_Epoch != this->m_Instance->RdpConnectionEpoch() ||
        this->m_Instance->ConsoleClosing() || !this->m_Instance->m_RdpClient) return;
    try
    {
        // Keep the control alive across COM calls which may dispatch a disconnect.
        auto client = this->m_Instance->m_RdpClient;
        client->ConnectWithEndpoint(pNetStream);
        if (this->m_Epoch != this->m_Instance->RdpConnectionEpoch()) return;
        client->Connect();
        if (this->m_Epoch != this->m_Instance->RdpConnectionEpoch()) return;
        this->m_Instance->m_RdpClientWindow.SetFocus();
    }
    catch (...)
    {
        // The connector ABI returns void: report transient attachment failures
        // through the existing disconnected/retry policy, never unwind into COM.
        this->OnConnectorError(winrt::to_hresult());
    }
}

void STDMETHODCALLTYPE NanaBox::RdpNamedPipeCallbacks::OnConnectorError(
    _In_ HRESULT hrError)
{
    if (this->m_Epoch != this->m_Instance->RdpConnectionEpoch() ||
        this->m_Instance->ConsoleClosing() || !this->m_Instance->m_RdpClient) return;
    try
    {
        this->m_Instance->RdpClientOnConnectorFailure(hrError);
        this->m_Instance->RdpClientOnDisconnected(exDiscReasonServerDeniedConnection);
    }
    catch (...)
    {
        ::OutputDebugStringW(L"Console connector error callback failed.\n");
    }
}

LRESULT NanaBox::MainWindow::OnProcessWork(UINT,WPARAM,LPARAM,BOOL&)
{
    if(this->m_ProcessQueue)this->m_ProcessQueue->Drain([this](nlohmann::json const& request)
    {
        if(request.value("OwnerWork",std::string())=="GuestToolIdentity")
            return nlohmann::json{{"RuntimeId",winrt::to_string(winrt::to_hstring(this->GuestRuntimeId()))}};
        if(request.value("OwnerWork",std::string())=="GuestToolMedia")
        {
            if(request.at("RuntimeId")!=winrt::to_string(winrt::to_hstring(this->GuestRuntimeId())))
                throw winrt::hresult_error(E_CHANGED_STATE);
            if(this->m_ConnectedRuntime)return this->ConnectedRequest("GuestToolMedia",{{"Request",request.at("Request")}});
            if(this->m_VirtualMachineRestarting)throw winrt::hresult_error(E_PENDING);
            return this->ExecuteGuestToolMediaRequest(request.at("Request"));
        }
        if(request.value("OwnerWork",std::string())=="VirtualPci")
        {
            if(this->m_ConnectedRuntime)return this->ConnectedRequest("VirtualPci",{{"Request",request.at("Request")}});
            if(this->m_VirtualMachineRestarting)throw winrt::hresult_error(E_PENDING);
            return this->ExecuteVirtualPciRequest(request.at("Request"));
        }
        if(this->m_ConnectedRuntime)return this->ConnectedRequest("GuestProcess",{{"Request",request}});
        this->RequireNoVirtualPciTransition();
        if(this->m_VirtualMachineRestarting)throw winrt::hresult_error(E_PENDING);return this->ExecuteGuestProcessRequest(request);
    });
    return 0;
}
