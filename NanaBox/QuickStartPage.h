#pragma once

#include "QuickStartPage.g.h"
#include "WorkspaceLaunchAdmission.h"
#include "WorkspaceRefreshPolicy.h"

#include <Windows.h>

#include <memory>
#include <optional>
#include <string>
#include <functional>
#include <vector>
#include <cstdint>
#include <winrt/Windows.UI.Xaml.Input.h>

namespace winrt
{
    using Windows::Foundation::IInspectable;
    using Windows::UI::Xaml::RoutedEventArgs;
}

namespace winrt::NanaBox::implementation
{
    struct QuickStartPage : QuickStartPageT<QuickStartPage>
    {
    public:

        QuickStartPage(
            _In_ HWND WindowHandle = nullptr,
            _Out_opt_ std::wstring* ConfigurationFilePath = nullptr,
            std::wstring const& HistoryKey = {},
            std::function<void(std::wstring const&)> Launcher = {},
            std::function<std::string(std::string const&)> GuestFilesystemAction = {});

        ~QuickStartPage();

        void InitializeComponent();
        void WorkspaceScopeChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void AddWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void RemoveWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceDoubleTapped(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs const&);
        void WorkspaceSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void WorkspaceSearchChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&);
        void RefreshWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void AddWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void ConnectWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void StartWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void RefreshWorkspaceConfigurationClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget CloneWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget WorkspaceDiagnosticsClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void StopWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void RemoveWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget ClearWorkspacesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void LaunchVirtualMachineButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CreateVirtualMachineButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void VirtualMachineSettingsButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CreateVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void ResizeVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CompactVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        winrt::fire_and_forget WcowUtilityVmButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget LayersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget ManagedContainersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HostedContainersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget ContainerCredentialGuardButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void HostNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestFilesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);


    private:

        struct Workspace
        {
            std::wstring Path, Name, Guest, ServiceName, ServiceRoot, SourcePath, RuntimeBuildDiagnostic;
            std::wstring RuntimeDiagnostic;
            std::string ManagedId, RuntimeState, StartPolicy, LastError, PendingAction, ForegroundRuntimeId;
            bool Managed = false;
            std::uint32_t Processors = 0;
            std::uint64_t Memory = 0;
            bool Exists = false, Valid = false;
        };
        std::function<void(std::wstring const&)> m_Launcher;
        std::function<std::string(std::string const&)> m_GuestFilesystemAction;
        bool m_DefaultDesktopFilesystemBackend = false;
        std::wstring m_HistoryKey;
        std::vector<std::wstring> m_HistoryPaths, m_FolderPaths;
        std::wstring m_ActiveFolder, m_LastRenderedScope;
        bool m_HasRenderedWorkspacePopulation = false;
        bool m_RebuildingScopes = false;
        void ReloadWorkspaceScopes();
        std::vector<Workspace> m_Workspaces;
        std::optional<::NanaBox::WorkspaceRefresh::WorkspaceCardView> m_RenderedWorkspaceCards;
        ::NanaBox::WorkspaceLaunchAdmission m_LaunchAdmission;
        winrt::Windows::UI::Xaml::DispatcherTimer m_Timer{nullptr};
        winrt::handle m_SettingsThread;
        bool m_Refreshing = false, m_RefreshPending = false;
        using WorkspaceActionReceipt = ::NanaBox::WorkspaceRefresh::ActionReceipt<winrt::hstring>;
        std::shared_ptr<WorkspaceActionReceipt> m_WorkspaceAction;
        bool m_ServiceInventoryComplete = false;
        std::vector<std::wstring> m_ManagedConfigurationPaths;
        bool m_WorkspaceActionManaged = true;
        std::string m_WorkspaceActionId;
        std::wstring m_WorkspaceActionServiceName, m_WorkspaceActionServiceRoot;
        ULONGLONG m_WorkspaceActionStarted = 0;
        ULONGLONG m_LastManagedRefresh = 0;
        winrt::fire_and_forget RefreshWorkspaces(bool Force);
        void InvalidateWorkspaceObservations();
        void RenderWorkspaces(std::optional<std::wstring> const& SelectedPath = std::nullopt,
            bool SelectFirstWhenMissing = true);
        void UpdateWorkspaceActions();
        std::wstring SelectedWorkspacePath();
        std::wstring BrowseWorkspace();
        void LaunchWorkspace(std::wstring const& Path);
        void OpenWorkspaceSettings(std::wstring const& Path);
        bool BeginManagedWorkspaceAction(char const* Action, Workspace const& Entry,
            std::shared_ptr<WorkspaceActionReceipt> Receipt = {});
        bool CompleteWorkspaceAction() noexcept;
        void ReportWorkspaceActionError(bool Refresh) noexcept;

        HWND m_WindowHandle;
        std::wstring* m_ConfigurationFilePath;
    };
}

namespace winrt::NanaBox::factory_implementation
{
    struct QuickStartPage :
        QuickStartPageT<QuickStartPage, implementation::QuickStartPage>
    {
    };
}
