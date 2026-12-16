#pragma once

#define _ATL_NO_AUTOMATIC_NAMESPACE
#include <atlbase.h>
#include <atltypes.h>

#define _WTL_NO_AUTOMATIC_NAMESPACE
#include <atlapp.h>
#include <atlcrack.h>

#include "RdpClient.h"
#include "RdpBase.h"
#include "HostCompute.h"
#include "ConfigurationManager.h"
#include "MirroredNetworking.h"
#include "VirtualMachineRuntime.h"
#include "NativeCheckpointOwnerQueue.h"
#include "HcsProcessOwnerQueue.h"

#include "MainWindowControl.h"
#include "ClassicResolutionProbe.h"
#include "EnhancedDisplaySubmission.h"
#include "ConsoleReconnectPolicy.h"
#include "ConsolePointerConfinement.h"
#include <optional>
#include "SerialTerminal.h"
#include "VirtualMachineCapture.h"
#include <atomic>
#include <functional>
#include <future>

namespace NanaBox
{
    int RunCheckpointWindowCloseTest(std::wstring const& Mode, std::wstring const& ReportPath);
    namespace MainWindowTimerEvents
    {
        enum
        {
            SyncDisplaySettings = 1,
            MirroredNetworkStatus = 2,
            ClipboardInput = 3,
            SaveDisplayZoom = 5,
        };
    }

    namespace MainWindowNotifications
    {
        enum
        {
            CaptureStateChanged = 1,
        };
    }

    // Neutral presentation policy; it says nothing about guest capabilities.
    enum class DisplayMode : unsigned { Manual = 0, AutoFit = 1, AutoResolution = 2 };

    enum class RdpClientMode : std::uint32_t
    {
        BasicSession = 0,
        EnhancedSession = 1,
        EnhancedVideoSyncedSession = 2
    };

    class MainWindow
        : public ATL::CWindowImpl<MainWindow>
        , protected VirtualMachineRuntime
    {
    public:

        DECLARE_WND_SUPERCLASS(
            L"NanaBoxMainWindow",
            L"Mile.Xaml.ContentWindow")

        BEGIN_MSG_MAP(MainWindow)
            MSG_WM_CREATE(OnCreate)
            MSG_WM_COMMAND(OnCommand)
            MSG_WM_TIMER(OnTimer)
            MSG_WM_SIZE(OnSize)
            MESSAGE_HANDLER(WM_MOVE, OnConsolePointerMessage)
            MESSAGE_HANDLER(WM_CANCELMODE, OnConsolePointerMessage)
            MSG_WM_SETFOCUS(OnSetFocus)
            MSG_WM_ACTIVATE(OnActivate)
            MSG_WM_CLOSE(OnClose)
            MSG_WM_DESTROY(OnDestroy)
            MSG_WM_QUERYENDSESSION(OnQueryEndSession)
            MESSAGE_HANDLER(WM_COPYDATA, OnForegroundShutdown)
            MESSAGE_HANDLER(WM_APP + 0x42, OnVirtualMachineExited)
            MESSAGE_HANDLER(WM_APP + 0x43, OnDisplayZoomChanged)
            MESSAGE_HANDLER(WM_APP + 0x44, OnDisplayModeChanged)
            MESSAGE_HANDLER(NativeCheckpointOwnerQueue::Message, OnCheckpointWork)
            MESSAGE_HANDLER(HcsProcessOwnerQueue::Message, OnProcessWork)
        END_MSG_MAP()

        MainWindow(
            std::wstring const& ConfigurationFilePath, bool ConnectExisting = false);

        nlohmann::json MemoryControllerSnapshot() const
        { return m_ConnectedRuntime ? m_ConnectedDynamicMemory : DynamicMemoryStatus(); }
        nlohmann::json m_ConnectedDynamicMemory;
        nlohmann::json CacheReclaimSnapshot() const
        { return m_ConnectedRuntime ? m_ConnectedCacheReclaim : CacheReclaimStatus(); }
        nlohmann::json m_ConnectedCacheReclaim;
        std::wstring m_RuntimeBuildDiagnostic;
        bool m_ConnectedRuntime = false;
        bool m_RuntimeNetworkIdentitySupported = false;
        bool m_RuntimeStatusKnown = true;
        bool m_RuntimeCanStart = false;
        bool m_RdpReconnectPending = false;
        nlohmann::json m_ConnectedInstance;
        nlohmann::json m_ConnectedService;
        nlohmann::json FindConnectedService();
        nlohmann::json ConnectedRequest(std::string const& Command, nlohmann::json Extra = nlohmann::json::object());
        void RefreshConnectedRuntime();
        void SetConsoleState(wchar_t const* Key);
        void RdpClientOnConnectorFailure(HRESULT Error);
        std::uint64_t RdpConnectionEpoch() const noexcept { return m_RdpConnectionEpoch; }
        bool ConsoleClosing() const noexcept { return m_ConsoleClosing; }

        int OnCreate(
            LPCREATESTRUCT lpCreateStruct);

        void OnCommand(
            UINT uNotifyCode,
            int nID,
            ATL::CWindow wndCtl);

        void OnTimer(
            UINT_PTR nIDEvent);

        void OnSize(
            UINT nType,
            CSize size);

        void OnSetFocus(
            ATL::CWindow wndOld);

        void OnActivate(
            UINT nState,
            BOOL bMinimized,
            ATL::CWindow wndOther);

        void OnClose();

        void OnDestroy();

        BOOL OnQueryEndSession(
            UINT nSource,
            UINT uLogOff);

    public:

        winrt::com_ptr<NanaBox::RdpClient> m_RdpClient;
        ConsoleControlCallbackGate m_RdpControlCallbacks;
        ATL::CWindow m_RdpClientWindow;

        void ReloadVirtualMachineSettings(std::function<void(winrt::hstring)> Completion);
        void RequestNetworkDiagnostics(bool Retry, std::function<void(winrt::hstring)> Completion);
        std::function<nlohmann::json(nlohmann::json const&)> NativeCheckpointOperation() const
        {
            auto queue=this->m_CheckpointQueue;
            return [queue](nlohmann::json const& request)
            {if(!queue)throw winrt::hresult_error(RO_E_CLOSED);return queue->Execute(request);};
        }

        winrt::guid GuestRuntimeId() const
        {
            if (!this->m_VirtualMachineRunning || this->m_VirtualMachinePaused || this->m_PowerTransitionPending ||
                this->m_VirtualMachineGuid.empty())
                throw winrt::hresult_error(E_FAIL, L"The guest must be running.");
            return winrt::guid(this->m_VirtualMachineGuid);
        }
        std::function<nlohmann::json(nlohmann::json const&)> VirtualPciOperation()const
        {
            auto queue=this->m_ProcessQueue;
            return [queue](nlohmann::json const& request)
            {if(!queue)throw winrt::hresult_error(RO_E_CLOSED);return queue->Execute({{"OwnerWork","VirtualPci"},{"Request",request}});};
        }
        std::function<nlohmann::json(nlohmann::json const&)> GuestProcessOperation()const
        {
            auto queue=this->m_ProcessQueue;
            return [queue](nlohmann::json const& request){if(!queue)throw winrt::hresult_error(RO_E_CLOSED);return queue->Execute(request);};
        }

        void RdpClientOnDisconnected(
            _In_ LONG DisconnectReason);

    private:

        NanaBox::SerialTerminal m_SerialTerminals[2];
        std::string m_SerialPipes[2];
        bool CanOpenSerialTerminal(std::string const& pipe) const noexcept;
        bool m_CloseAfterStop = false;
        void StartStoppedVirtualMachine();
        ATL::CWindow m_DisplayViewport;
        DisplayMode m_ClassicDisplayMode = DisplayMode::Manual;
        ClassicResolutionProbe m_ClassicResolutionProbe;
        std::optional<bool> m_ClassicResolutionRetrySavePending;
        void SyncClassicResolution();
        void RememberClassicResolutionRetry(bool Previous);
        LRESULT OnDisplayModeChanged(UINT, WPARAM, LPARAM, BOOL&);
        unsigned m_DisplayZoom = 100;
        bool m_ManualDisplayZoom = false;
        bool m_DisplayZoomCanEnlarge = false;
        bool m_DisplayZoomSavePending = false;
        bool m_LayingOutDisplayViewport = false;
        int m_DisplayScrollX = 0;
        int m_DisplayScrollY = 0;
        winrt::hstring m_DisplayZoomPreferenceStatus;
        void InitializeDisplayZoom();
        void LayoutDisplayViewport();
        void UpdateDisplayZoomControl();
        void SaveDisplayZoomPreference() noexcept;
        LRESULT OnDisplayZoomChanged(UINT, WPARAM, LPARAM, BOOL&);
        static LRESULT CALLBACK DisplayViewportSubclass(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

        WTL::CIcon m_ApplicationIcon;
        winrt::com_ptr<IRDPENCPlatformContext> m_PlatformContext;
        winrt::com_ptr<IRDPENCNamedPipeDirectConnectorCallbacks> m_RdpNamedPipeCallbacks;
        winrt::com_ptr<IRDPENCNamedPipeDirectConnector> m_RdpNamedPipe;
        std::uint64_t m_RdpConnectionEpoch = 0;
        bool m_ConsoleClosing = false;
        const int m_MainWindowControlHeight = 48;
        int m_RecommendedMainWindowControlHeight = m_MainWindowControlHeight;
        winrt::NanaBox::MainWindowControl m_MainWindowControl;
        bool m_VirtualMachineRestarting = false;
        std::shared_ptr<NativeCheckpointOwnerQueue> m_CheckpointQueue;
        std::shared_ptr<HcsProcessOwnerQueue> m_ProcessQueue;
        LRESULT OnForegroundShutdown(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnProcessWork(UINT,WPARAM,LPARAM,BOOL&);
        RdpClientMode m_RdpClientMode = RdpClientMode::BasicSession;
        bool m_RedirectKeyboardNavigation = true;
        bool m_NeedRdpClientModeChange = false;
        CSize m_RecommendedDisplayResolution = CSize(1024, 768);
        std::uint32_t m_RecommendedZoomLevel = 100;
        CSize m_DisplayResolution = CSize(1024, 768);
        EnhancedDisplaySubmission m_EnhancedDisplaySubmission;
        UINT64 m_SyncDisplaySettingsCheckPoint = 0;
        RECT m_RememberedMainWindowRect;
        LONG_PTR m_RememberedMainWindowStyle;
        std::wstring m_WindowTitle;
        std::wstring m_ConsoleState;
        HRESULT m_LastConnectorFailure = S_OK;
        ConsolePointer::ClipLease m_ConsolePointerClip;
        void RefreshConsolePointerClip(bool Acquire = false) noexcept;
        void ReleaseConsolePointerClip() noexcept;
        LRESULT OnConsolePointerMessage(UINT Message, WPARAM, LPARAM, BOOL& Handled);
        bool m_VirtualMachineNeverConnected = false;
        bool m_VmmsCertificateCreationAttempted = false;
        std::future<std::wstring> m_ClipboardInput;
        std::shared_ptr<std::atomic<bool>> m_ClipboardInputStop;
        UINT_PTR m_ClipboardInputGeneration = 0;

        winrt::handle m_RecordingThread;
        winrt::handle m_ScreenshotThread;
        winrt::handle m_RecordingStop;
        std::atomic<bool> m_Recording = false;
        winrt::handle m_ScreenshotStop;
        winrt::IRandomAccessStream m_Screenshot = nullptr;

        void StartCapture(_In_ bool Recording);

        LRESULT OnVirtualMachineExited(UINT, WPARAM, LPARAM, BOOL&);
        LRESULT OnCheckpointWork(UINT, WPARAM, LPARAM, BOOL&);
        void UpdatePowerControls();
        void SetVirtualMachinePaused(bool Paused);
        void CleanupExitedVirtualMachine();
        void SaveAndCloseVirtualMachine();

        void InitializeVirtualMachine();

        void TryReloadVirtualMachine();

        void RdpClientOnRemoteDesktopSizeChange(
            _In_ LONG Width,
            _In_ LONG Height);

        void RdpClientOnLoginComplete();

        void RdpClientOnRequestGoFullScreen();

        void RdpClientOnRequestLeaveFullScreen();

        void RdpClientOnRequestContainerMinimize();

        void RdpClientOnConfirmClose(
            _Out_ VARIANT_BOOL* pfAllowClose);

        void RdpClientOnFocusReleased(
            _In_ INT Direction);

        void RdpClientInitialize();

        void RdpClientUninitialize();

        void RdpClientConnect();
    };

    struct RdpNamedPipeCallbacks : Mile::ComObject<
        RdpNamedPipeCallbacks,
        IRDPENCNamedPipeDirectConnectorCallbacks>
    {
    public:

        RdpNamedPipeCallbacks(
            _In_ MainWindow* Instance, std::uint64_t Epoch);

        void STDMETHODCALLTYPE OnConnectionCompleted(
            _In_ IUnknown* pNetStream);

        void STDMETHODCALLTYPE OnConnectorError(
            _In_ HRESULT hrError);

    private:

        MainWindow* m_Instance;
        std::uint64_t m_Epoch;
    };
}
