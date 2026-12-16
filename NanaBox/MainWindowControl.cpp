#include "pch.h"
#include "LocalizedText.h"
#include "MainWindowControl.h"
#if __has_include("MainWindowControl.g.cpp")
#include "MainWindowControl.g.cpp"
#endif

#include <ShObjIdl_core.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace winrt
{
    using Windows::UI::Xaml::Controls::AppBarToggleButton;
}

namespace winrt::NanaBox::implementation
{
    MainWindowControl::MainWindowControl(
        _In_ HWND WindowHandle, bool EnableStore) :
        m_WindowHandle(WindowHandle)
    {
        UNREFERENCED_PARAMETER(EnableStore);
    }

    void MainWindowControl::InitializeComponent()
    {
        MainWindowControlT::InitializeComponent();
        this->m_TogglesReady = true;


    }

    void MainWindowControl::SetNetworkAdapters(
        std::vector<::NanaBox::NetworkAdapterConfiguration> const& Adapters,
        bool Enabled, std::function<void(size_t, bool)> ChangeConnection, std::uint32_t ActiveSchemaMinor)
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        auto Items = this->NetworkFlyout().Items();
        Items.Clear();
        this->NetworkMenuButton().IsEnabled(Enabled && !Adapters.empty());
        for (size_t Index = 0; Index < Adapters.size(); ++Index)
        {
            auto const& Adapter = Adapters[Index];
            MenuFlyoutSubItem Device;
            Device.Icon(SymbolIcon{winrt::Windows::UI::Xaml::Controls::Symbol::World});
            auto Name = Adapter.Name.empty()
                ? ::NanaBox::GetAppLocalizedString(L"MainWindow/NetworkAdapter") + L" " + winrt::to_hstring(Index + 1)
                : winrt::to_hstring(Adapter.Name);
            Device.Text(Name);
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(
                Device, L"NetworkAdapter" + winrt::to_hstring(Index));
            for (bool Connected : {true, false})
            {
                ToggleMenuFlyoutItem Action;
                bool CanConnect = !Adapter.PortSettings.Configured || ActiveSchemaMinor >= 4;
                Action.Text(::NanaBox::GetAppLocalizedString(Connected
                    ? (!Adapter.Connected && !CanConnect ? L"MainWindow/ConnectRequiresStoppedGuest" : L"MainWindow/ConnectAdapter")
                    : L"MainWindow/DisconnectAdapter"));
                Action.IsChecked(Adapter.Connected == Connected);
                Action.IsEnabled(Enabled && Adapter.Connected != Connected && (!Connected || CanConnect));
                winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(
                    Action, (Connected ? L"ConnectAdapter" : L"DisconnectAdapter") + winrt::to_hstring(Index));
                Action.Click([ChangeConnection, Index, Connected](auto const&, auto const&)
                {
                    if (ChangeConnection) ChangeConnection(Index, Connected);
                });
                Device.Items().Append(Action);
            }
            Items.Append(Device);
        }
    }

    void MainWindowControl::SetToggleState(winrt::Windows::UI::Xaml::Controls::AppBarToggleButton const& Button, bool Checked)
    {
        const bool Previous = this->m_SynchronizingToggle;
        this->m_SynchronizingToggle = true;
        auto Restore = Mile::ScopeExitTaskHandler([&]() { this->m_SynchronizingToggle = Previous; });
        Button.IsChecked(Checked);
    }

    void MainWindowControl::AutoResolutionRetryClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (!this->m_TogglesReady || this->m_SynchronizingZoom) return;
        ::PostMessageW(this->m_WindowHandle, WM_APP + 0x44, 2, this->m_DisplayConnectionEpoch);
    }

    void MainWindowControl::SetDisplayMode(bool Classic, unsigned Mode, bool ResolutionAllowed, LPARAM Epoch)
    {
        this->m_DisplayConnectionEpoch = Epoch;
        this->m_SynchronizingZoom = true;
        auto Restore = Mile::ScopeExitTaskHandler([&]() { this->m_SynchronizingZoom = false; });
        this->DisplayModeSelector().Visibility(Classic ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->AutoResolutionMode().IsEnabled(ResolutionAllowed);
        this->AutoResolutionRetryButton().Visibility(Classic && ResolutionAllowed && Mode == 2 ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->DisplayModeSelector().SelectedIndex(static_cast<int>(Mode));
        this->DisplayZoomSlider().IsEnabled(!Classic || Mode == 0);
        this->DisplayZoomResetButton().IsEnabled(!Classic || Mode == 0);
    }

    void MainWindowControl::DisplayModeChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (!this->m_TogglesReady || this->m_SynchronizingZoom) return;
        auto Mode = this->DisplayModeSelector().SelectedIndex();
        if (Mode >= 0 && Mode <= 2) ::PostMessageW(this->m_WindowHandle, WM_APP + 0x44, Mode, this->m_DisplayConnectionEpoch);
    }

    void MainWindowControl::SetDisplayZoom(unsigned Percentage, unsigned Maximum, winrt::hstring const& Status)
    {
        this->m_SynchronizingZoom = true;
        auto Restore = Mile::ScopeExitTaskHandler([&]() { this->m_SynchronizingZoom = false; });
        this->DisplayZoomSlider().Maximum(Maximum);
        this->DisplayZoomSlider().Value(Percentage);
        this->DisplayZoomPercentage().Text(winrt::to_hstring(Percentage) + L"%");
        this->DisplayZoomStatus().Text(Status);
        this->DisplayZoomStatus().Visibility(Status.empty()
            ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
    }

    void MainWindowControl::DisplayZoomChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& Args)
    {
        if (!this->m_TogglesReady || this->m_SynchronizingZoom) return;
        auto Percentage = static_cast<unsigned>(Args.NewValue() + 0.5);
        this->DisplayZoomPercentage().Text(winrt::to_hstring(Percentage) + L"%");
        ::PostMessageW(this->m_WindowHandle, WM_APP + 0x43, Percentage, 0);
    }

    void MainWindowControl::DisplayZoomResetClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->SetDisplayZoom(100, static_cast<unsigned>(this->DisplayZoomSlider().Maximum()));
        ::PostMessageW(this->m_WindowHandle, WM_APP + 0x43, 100, 0);
    }

    void MainWindowControl::EnhancedSessionButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::EnterEnhancedSession,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::EnterBasicSession,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::SerialTerminalButtonClick(winrt::IInspectable const& sender, winrt::RoutedEventArgs const&)
    {
        ::PostMessageW(this->m_WindowHandle, WM_COMMAND,
            MAKEWPARAM(sender == this->SerialTerminal2Button() ? NanaBox::MainWindowCommands::OpenSerialTerminal2 :
                NanaBox::MainWindowCommands::OpenSerialTerminal, BN_CLICKED), 0);
    }

    void MainWindowControl::FullScreenButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::EnterFullScreen,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::PauseVirtualMachineButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::PauseVirtualMachine,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::ResumeVirtualMachine,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::PowerActionClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Action = winrt::unbox_value<winrt::hstring>(
            Sender.as<winrt::Windows::UI::Xaml::Controls::MenuFlyoutItem>().Tag());
        unsigned Command = NanaBox::MainWindowCommands::ShutdownVirtualMachine;
        if (Action == L"Start") Command = NanaBox::MainWindowCommands::StartVirtualMachine;
        else if (Action == L"PowerOff") Command = NanaBox::MainWindowCommands::PowerOffVirtualMachine;
        else if (Action == L"Restart") Command = NanaBox::MainWindowCommands::RestartVirtualMachine;
        else if (Action == L"ForceRestart") Command = NanaBox::MainWindowCommands::ForceRestartVirtualMachine;
        ::PostMessageW(this->m_WindowHandle, WM_COMMAND, MAKEWPARAM(Command, BN_CLICKED), 0);
    }

    void MainWindowControl::NativeCheckpointsClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {::PostMessageW(this->m_WindowHandle,WM_COMMAND,MAKEWPARAM(NanaBox::MainWindowCommands::NativeCheckpoints,BN_CLICKED),0);}

    void MainWindowControl::RestartVirtualMachineButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::RestartVirtualMachine,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::VirtualMachineSettingsButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::VirtualMachineSettings,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::RedirectKeyboardNavigationButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::RedirectKeyboardNavigation,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::ReleaseKeyboardNavigation,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::RestoreVirtualMachineWindowSizeButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::RestoreVirtualMachineWindowSize,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::TypeClipboardTextButtonClick(
        winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        ::PostMessageW(this->m_WindowHandle, WM_COMMAND,
            MAKEWPARAM(NanaBox::MainWindowCommands::TypeClipboardText, BN_CLICKED), 0);
    }

    void MainWindowControl::CopyScreenshotButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CopyScreenshot,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::RecordVideoButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::ToggleRecording,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::CreateVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CreateVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::ResizeVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::ResizeVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::CompactVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CompactVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::AboutButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::About,
                BN_CLICKED),
            0);
    }

}
