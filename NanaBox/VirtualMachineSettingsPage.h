#pragma once

#include "VirtualMachineSettingsPage.g.h"

#include "NanaBox.Configuration.Specification.h"
#include "RdpClient.h"
#include "HostCompute.h"
#include "HcnLoadBalancerSettings.h"
#include "GuestFilesystemManagement.h"

#include <string>
#include <functional>
#include <memory>
#include <atomic>
#include <vector>

namespace NanaBox
{
    class MainWindow;
    class StructuredSettingsEditor;
    class NativeCheckpointPolicyView;
    class NativeRuntimeLifecycleView;
    class HcsComputeOptionsView;
    class HcsGuestServicesOptionsView;
    class HcsNetworkAdapterOptionsView;
    class HcsVirtioSerialView;
    class VirtualPMemView;
    class VirtualPciView;
    class HostNatDhcpView;
    class GuestIPv4View;

    struct SettingsHostOperations
    {
        std::function<std::vector<HostNetworkInfo>()> EnumerateNetworks = EnumerateHostNetworks;
        std::function<HostNetworkInfo(winrt::guid const&)> QueryNetwork = QueryHostNetwork;
        std::function<void(winrt::hstring const&, bool, winrt::hstring const&)> CreateNetwork = CreateManagedNetwork;
        std::function<void(winrt::guid const&)> DeleteNetwork = DeleteManagedNetwork;
        std::function<winrt::hstring(winrt::hstring const&, winrt::hstring const&)> Manage = RunHostManagement;
        std::function<winrt::hstring(bool)> NetworkDiagnostics;
        std::function<std::string(std::string const&, std::wstring const&, std::string const&,
            bool, std::shared_ptr<std::atomic<bool>> const&)> GuestAction;
        std::function<winrt::hstring(winrt::hstring const&, std::wstring const&)> ExternalAction;
        std::function<void(std::wstring const&, winrt::hstring const&)> ReportTestResult;
        std::function<std::string(std::string const&)> RuntimeServiceAction;
        std::function<std::string(std::string const&,std::uint64_t)> GuestFilesystemProvision;
        std::function<std::string(std::string const&)> GuestFilesystemSessionAction;
        std::function<std::string(std::string const&)> GuestFilesystemMaintenance;
        std::function<std::string(std::string const&)> NativeCheckpointAction;
        bool NativeCheckpointVisualSequence=false; // Set only by the app-owned mock factory.
        std::function<std::string(std::string const&)> GuestProcessAction;
        std::function<std::string(std::string const&)> VirtualPciAction;
        std::function<std::string()> GuestProcessBind;
        std::function<std::string(std::string const&,std::string const&)> GuestLinuxShutdown;
        std::function<std::string(std::string const&)> GuestGpuMaintenance;
        std::function<std::string(std::string const&)> GuestIPv4Configuration;
        std::function<std::string(std::string const&)> CheckpointArtifactAction;
        std::function<std::string(std::string const&)> LinuxGuestProfileExport;
        std::function<std::string(std::wstring const&)> CapturePhysicalDiskIdentity;
    };
}

namespace winrt::NanaBox
{
    using ::NanaBox::MainWindow;
}

namespace winrt
{
    using Windows::Foundation::IInspectable;
    using Windows::UI::Xaml::RoutedEventArgs;
    using Windows::UI::Xaml::Controls::CheckBox;
    using Windows::UI::Xaml::Controls::ComboBox;
    using Windows::UI::Xaml::Controls::StackPanel;
    using Windows::UI::Xaml::Controls::TextBox;
}

namespace winrt::NanaBox::implementation
{
    struct VirtualMachineSettingsPage :
        VirtualMachineSettingsPageT<VirtualMachineSettingsPage>
    {
    public:

        VirtualMachineSettingsPage(
            _In_ HWND WindowHandle = nullptr,
            std::wstring const& ConfigurationFilePath = std::wstring(),
            std::wstring const& Name = std::wstring(),
            _In_opt_ NanaBox::MainWindow* MainWindow = nullptr,
            std::function<std::string(std::string const&)> GuestQuery = {},
            std::shared_ptr<::NanaBox::SettingsHostOperations> HostOperations = {},
            bool HostOnly = false);

        ~VirtualMachineSettingsPage();

        void InitializeComponent();

        void ReloadButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void GuestFilesystemAccessChanged(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void GuestFilesystemAccessAliasChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&);
        void GuestFilesystemAccessAddUserClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void GuestFilesystemAccessRemoveUserClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void GuestFilesystemAccessUserSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void UpdateGuestFilesystemAccessUserActions();
        winrt::fire_and_forget LoadGuestFilesystemAccessUsers();
        winrt::fire_and_forget GuestFilesystemHostActionClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestFilesystemDesktopActionClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestFilesystemMaintenanceActionClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget NativeCheckpointsClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestProcessesClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestLinuxLifecycleClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GpuDeploymentClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestGpuMaintenanceClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget CheckpointArtifactsClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget LinuxGuestProfileClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HostCpuGroupsClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HcsNamespacesClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HcnObservationClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void OpenButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void ReferenceButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void ValidateConfigurationButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void ApplyButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void RefreshDriveButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void RefreshDeviceButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void GuestTypeSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        winrt::fire_and_forget GuestToolsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget RunGuestToolsQuery(std::string Resource,
            std::function<std::string(std::string const&)> Query);
        void SetGuestToolsBusy(bool Busy, bool Cancellable = false);

        void NetworkDiagnosticsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget RunHostPreflight();
        void RefreshNetworksButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void CreateNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget DeleteNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void InspectNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HostManagementButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget CloneNativeVmClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget NativeVmDiagnosticsClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HcsVmGroupFileAccessClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget HcnResourceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void HcnResourceSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void HcnKindChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        winrt::fire_and_forget VmmsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void VmmsSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void VmmsDeviceSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void VmmsNicMacModeChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void DiskManagerButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget RunDiskManagerOperation(winrt::hstring Action, winrt::hstring Path, std::uint64_t Size);
        void SerialPipeButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void AddGpuDeviceButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void AddNetworkAdapterButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void AddScsiDeviceButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void AddPlan9ShareButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

        void AddVirtualSmbShareButtonClick(
            winrt::IInspectable const& Sender,
            winrt::RoutedEventArgs const& Arguments);

    private:

        struct GpuDeviceSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::TextBox DeviceInterface = nullptr;
            winrt::TextBox PartitionId = nullptr;
        };

        struct NetworkAdapterSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::TextBox Name = nullptr;
            std::string EndpointId;
            winrt::CheckBox Connected = nullptr;
            winrt::CheckBox RetainDisconnectedDevice = nullptr;
            bool PortConfigured = false;
            winrt::CheckBox AllowMacSpoofing = nullptr, AllowDhcpServer = nullptr, RouterGuard = nullptr;
            std::optional<bool> ProtectedNetwork, GuestDeviceNaming;
            winrt::CheckBox VlanEnabled = nullptr, BandwidthEnabled = nullptr, AllowTeaming = nullptr;
            winrt::CheckBox VmqEnabled = nullptr, IpsecEnabled = nullptr;
            winrt::TextBox VlanId = nullptr, MinimumBandwidth = nullptr, MaximumBandwidth = nullptr, IpsecSaLimit = nullptr;
            winrt::Windows::UI::Xaml::Controls::Button PortMirroring = nullptr;
            winrt::TextBox MacAddress = nullptr;
            winrt::Windows::UI::Xaml::Controls::Button MacAddressMode = nullptr;
            std::string InitialMacAddressMode, InitialMacAddress;
            std::shared_ptr<::NanaBox::HcsNetworkAdapterOptionsView> HcsOptions;
            std::shared_ptr<::NanaBox::GuestIPv4View> GuestIPv4;
            bool MacModeExplicit = false;
            winrt::TextBox NetworkId = nullptr;
            winrt::ComboBox NetworkPicker = nullptr;
            winrt::TextBox FirewallCreatorId = nullptr;
            winrt::TextBox SuggestedSwitchId = nullptr;
            winrt::TextBox SuggestedSwitchName = nullptr;
            winrt::TextBox SuggestedSwitchSubnet = nullptr;
        };

        struct ScsiDeviceSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::ComboBox Type = nullptr;
            winrt::TextBox Path = nullptr;
            winrt::StackPanel PhysicalDiskControls = nullptr;
            winrt::Windows::UI::Xaml::Controls::Button PhysicalDiskConfirmButton = nullptr;
            winrt::Windows::UI::Xaml::Controls::TextBlock PhysicalDiskStatus = nullptr;
            std::string PhysicalDiskIdentity;
            std::uint64_t PhysicalDiskRevision = 0;
            bool PhysicalDiskConfirmationRunning = false;
            winrt::ComboBox Controller = nullptr;
            winrt::Windows::UI::Xaml::Controls::Button Location = nullptr;
            winrt::Windows::UI::Xaml::Controls::TextBlock LocationValue = nullptr;
            std::vector<winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem> Locations;
            std::string ControllerId;
            std::uint32_t Slot = 0;
        };

        struct ScsiControllerSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::TextBox Name = nullptr;
            winrt::Windows::UI::Xaml::Controls::Button Remove = nullptr;
            std::string Id;
        };

        struct Plan9ShareSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::CheckBox ReadOnly = nullptr;
            winrt::CheckBox AutoMount = nullptr;
            winrt::CheckBox LinuxMetadata = nullptr;
            winrt::CheckBox CaseSensitive = nullptr;
            winrt::CheckBox UseShareRootIdentity = nullptr;
            winrt::CheckBox AllowOptions = nullptr;
            winrt::CheckBox AllowSubPaths = nullptr;
            winrt::CheckBox UnlimitedConnections = nullptr;
            winrt::TextBox AllowedFiles = nullptr;
            winrt::TextBox Port = nullptr;
            winrt::TextBox Path = nullptr;
            winrt::TextBox Name = nullptr;
        };

        struct VirtualSmbShareSettings
        {
            winrt::StackPanel Container = nullptr;
            winrt::CheckBox ReadOnly = nullptr;
            winrt::CheckBox AutoMount = nullptr;
            winrt::CheckBox NoDirectmap = nullptr;
            std::map<std::string, winrt::ComboBox> Options;
            winrt::TextBox Path = nullptr;
            winrt::TextBox Name = nullptr;
        };

        std::shared_ptr<::NanaBox::SettingsHostOperations> m_HostOperations;
        std::shared_ptr<::NanaBox::StructuredSettingsEditor> m_NetworkEditor, m_HcnEditor, m_QueryEditor, m_SystemEditor;
        std::shared_ptr<::NanaBox::NativeCheckpointPolicyView> m_NativeCheckpointPolicy;
        std::shared_ptr<::NanaBox::NativeRuntimeLifecycleView> m_NativeRuntimeLifecycle;
        std::shared_ptr<::NanaBox::HcsComputeOptionsView> m_HcsComputeOptions;
        std::shared_ptr<::NanaBox::HcsVirtioSerialView> m_VirtioSerial;
        std::shared_ptr<::NanaBox::VirtualPMemView> m_VirtualPMem;
        std::shared_ptr<::NanaBox::VirtualPciView> m_VirtualPci;
        std::shared_ptr<::NanaBox::HostNatDhcpView> m_HostNatDhcp;
        std::shared_ptr<::NanaBox::HcsGuestServicesOptionsView> m_HcsGuestServices;
        bool m_GuestToolsRunning = false;
        bool m_GuestFilesystemHostRunning = false;
        ::NanaBox::GuestFilesystemApprovalSelection m_GuestFilesystemApproval;
        std::shared_ptr<std::atomic<bool>> m_GuestCancellation;
        std::function<std::string(std::string const&)> m_GuestQuery;
        bool m_DiskOperationRunning = false;
        bool m_HostManagementRunning = false;
        std::string m_HcnAdoptionId, m_HcnAdoptionProperties;
        std::string m_HcnModifyId, m_HcnModifyKind, m_HcnModifyProperties;
        bool m_HcnResourceRunning = false;
        ::NanaBox::HcnLoadBalancerSettings::EditSession m_HcnLoadBalancerEdit;
        struct HcnLiveSubscription;
        std::unique_ptr<HcnLiveSubscription> m_HcnLiveSubscription;
        winrt::Windows::UI::Xaml::DispatcherTimer m_HcnLiveTimer{nullptr};
        std::uint64_t m_HcnLiveGeneration = 0, m_HcnInventoryRevision = 0;
        bool m_HcnLiveReadRunning = false, m_HcnCommandPending = false;
        void StartHcnLiveRefresh();
        void StopHcnLiveRefresh() noexcept;
        void PollHcnLiveRefresh();
        static winrt::fire_and_forget ReadHcnLiveInventory(
            winrt::weak_ref<VirtualMachineSettingsPage> Weak,
            std::shared_ptr<::NanaBox::SettingsHostOperations> Operations,
            std::string Kind, std::uint64_t Generation, std::uint64_t Revision, std::uint64_t Notification,
            std::string InspectedLoadBalancer);
        void InvalidateHcnInventory();
        void UpdateHcnDependentPickers(nlohmann::json const& Parents, nlohmann::json const& Endpoints);
        void UpdateHcnResourcePicker(nlohmann::json const& Items, std::string const& Preferred, bool PreserveSelection);
        winrt::fire_and_forget RunHcnResourceOperation(winrt::hstring Action, std::string Arguments);
        std::uint64_t m_VmmsSelectionGeneration = 0, m_VmmsNicGeneration = 0;
        bool m_UpdatingVmmsInventory = false;
        std::string m_VmmsNicSnapshot;
        void ResetVmmsNicControls();
        winrt::fire_and_forget ReadVmmsNicState(std::string VMId, std::string DeviceId, std::uint64_t Generation);
        bool m_VmmsRunning = false;
        winrt::fire_and_forget RunVmmsOperation(winrt::hstring Action, std::string Arguments);
        bool m_NetworkManagementRunning = false;
        std::vector<::NanaBox::HostNetworkInfo> m_HostNetworks;
        void SetNetworkManagementBusy(bool Busy);
        winrt::fire_and_forget RunNetworkManagementOperation(winrt::hstring Action, winrt::hstring Value = {}, bool Firewall = false, winrt::hstring CustomSettings = {});
        winrt::fire_and_forget RunHostManagementOperation(winrt::hstring Action, std::string Arguments);
        void UpdateHostNicSelection();
        void UpdateHostNicActions();
        void SelectHostNetworkContext(std::wstring const& Id, bool Changed);
        void UpdateHostSwitchForm();
        std::string m_HostSwitchInventory = "[]";
        std::string m_SelectedHostSwitchId;
        std::string m_SelectedHostNicId;
        bool m_UpdatingHostNicControls = false;
        bool m_UpdatingHostSwitchForm = false;
        std::string m_PhysicalAdapterInventory = "[]";
        std::string m_HostNicInventory = "[]";
        bool m_HostOnly = false;
        HWND m_WindowHandle = nullptr;
        std::wstring m_ConfigurationFilePath;
        std::string m_LoadedConfigurationContent;
        NanaBox::VirtualMachineConfiguration m_Configuration;
        NanaBox::MainWindow* m_MainWindow = nullptr;
        bool m_ApplyPending = false;
        std::uint64_t m_ApplyGeneration = 0;
        winrt::com_ptr<NanaBox::RdpClient> m_EnumerationClient;
        std::vector<GpuDeviceSettings> m_GpuDeviceSettings;
        std::vector<NetworkAdapterSettings> m_NetworkAdapterSettings;
        std::vector<ScsiDeviceSettings> m_ScsiDeviceSettings;
        std::vector<ScsiControllerSettings> m_ScsiControllerSettings;
        bool m_UpdatingScsiChoices = false;
        bool m_UpdatingNativeUefiChoices = false, m_NativeUefiChoicesDirty = false;
        std::string m_NativeUefiController;
        void AddScsiController(NanaBox::ScsiControllerConfiguration const& Configuration);
        void RefreshScsiChoices();
        void RefreshNativeUefiChoices();
        void UpdateScsiLocationChoices(winrt::StackPanel const& Container);
        void ScsiAddressChanged(winrt::StackPanel const& Container, bool ControllerChanged,
            std::uint32_t RequestedSlot = UINT32_MAX);
        std::vector<Plan9ShareSettings> m_Plan9ShareSettings;
        std::vector<VirtualSmbShareSettings> m_VirtualSmbShareSettings;

        void SetOperationResult(std::wstring const& Id, winrt::hstring const& Raw);
        void ReloadConfiguration();
        void ShowConfigurationError();

        void UpdateWindowTitle();

        void PopulateControls();
        void RefreshDynamicMemoryStatus();
        void RefreshCacheReclaimStatus();
        void PopulateCompatibilityPolicies();
        std::vector<std::pair<std::string, winrt::CheckBox>> m_CompatibilityPolicyChoices;
        void RebuildNavigation();
        void RefreshNavigationLabels();
        void SelectNavigation(winrt::Windows::UI::Xaml::Controls::TreeViewNode const& Node);
        void BindNavigationContainers();
        struct NavigationEntry
        {
            winrt::Windows::UI::Xaml::Controls::TreeViewNode Node{nullptr};
            winrt::Windows::UI::Xaml::Controls::ScrollViewer Section{nullptr};
            winrt::StackPanel Device{nullptr};
            std::wstring Id;
        };
        std::vector<NavigationEntry> m_NavigationEntries;
        bool m_PopulatingControls = false;
        std::uint64_t m_GuestFilesystemUsersRefresh = 0;
        bool m_NavigationUpdating = false;
        bool m_NavigationAccessibilityBound = false;
        std::wstring m_SelectedNavigation = L"TabGeneral";
        winrt::Windows::UI::Xaml::Controls::TreeViewNode m_ActiveNavigationNode{nullptr};
        std::wstring m_ActiveNavigation;

        NanaBox::VirtualMachineConfiguration ReadConfiguration();

        void RefreshDrives();

        void RefreshDevices();

        void AddGpuDevice(
            std::string const& DeviceInterface,
            _In_ std::uint16_t PartitionId);

        void AddNetworkAdapter(
            NanaBox::NetworkAdapterConfiguration const& Configuration,
            _In_ bool Existing = false);

        void BrowseScsiDevicePath(
            winrt::ComboBox const& Type,
            winrt::TextBox const& Path);

        void AddScsiDevice(
            NanaBox::ScsiDeviceConfiguration const& Configuration,
            _In_ bool Existing = false);

        winrt::fire_and_forget ConfirmPhysicalDisk(winrt::StackPanel Container);

        void AddPlan9Share(
            NanaBox::Plan9ShareConfiguration const& Configuration);

        void AddVirtualSmbShare(
            NanaBox::VirtualSmbShareConfiguration const& Configuration, bool Existing = false);
    };
}

namespace winrt::NanaBox::factory_implementation
{
    struct VirtualMachineSettingsPage : VirtualMachineSettingsPageT<
        VirtualMachineSettingsPage,
        implementation::VirtualMachineSettingsPage>
    {
    };
}
