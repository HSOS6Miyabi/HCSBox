#include "pch.h"
#include "RuntimeBuildIdentity.h"
#include "RuntimePresence.h"
#include "RuntimeControl.h"
#include "QuickStartPage.h"
#if __has_include("QuickStartPage.g.cpp")
#include "QuickStartPage.g.cpp"
#endif

#include "Utils.h"

#include "NanaBoxResources.h"

#include <ShlObj.h>

#include "ConfigurationManager.h"
#include "WorkspaceHistory.h"
#include "WorkspaceCatalog.h"
#include "GuestFilesystemCatalogView.h"
#include "RuntimeService.h"
#include "WcowUtilityVmView.h"
#include "HcsCloneManagerView.h"
#include "HcsRuntimeDiagnosticsBinding.h"
#include "HcsLayerView.h"
#include "HcsContainerCredentialGuardView.h"
#include "HcsContainerOptionsView.h"
#include "HcsHostedContainerView.h"
#include "HostCompute.h"
#include "GuestFilesystemSessionClient.h"
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <filesystem>
#include <shellapi.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <chrono>
#include <winrt/Windows.UI.Text.h>
#include <string_view>
#include <map>

namespace
{
    struct WelcomeString { wchar_t const* Key; wchar_t const* English; wchar_t const* Chinese; };
    constexpr WelcomeString WelcomeStrings[] = {
        {L"WorkspaceSelectionAmbiguous", L"Multiple workspace records share this path; selection unavailable.", L"多个工作区记录使用同一路径，无法选择。"},
        {L"WorkspaceConnectStateUnavailable", L"The VM state is unavailable. Refresh the workspace before trying to connect.", L"暂时无法获取虚拟机状态。请刷新工作区后再尝试连接。"},
        {L"WorkspaceConnectTransition", L"The VM is changing state. Wait for the transition to finish before connecting.", L"虚拟机正在切换状态。请等待切换完成后再连接。"},
        {L"WorkspaceSelectedStateUnavailable", L"VM state is unavailable; power and console controls are disabled until it can be read.", L"暂时无法获取虚拟机状态；电源和控制台操作已禁用。"},
        {L"WorkspaceStartInventoryBlocked", L"Start is unavailable because the runtime service inventory could not be fully read. Refresh the workspace before starting.", L"无法完整读取运行时服务清单，暂不能启动。请先刷新工作区。"},
        {L"WorkspaceConnectStopped", L"Start the virtual machine before connecting to its console.", L"请先启动虚拟机，再连接控制台。"},
        {L"WorkspaceAwaitingObservation", L"Action returned; waiting for a fresh runtime observation…", L"操作已返回，正在等待最新的运行状态…"},
        {L"WorkspaceServiceActionQueued", L"The runtime service reports a queued action for this VM.", L"运行服务报告此虚拟机有待处理操作。"},
        {L"WorkspaceActionPending", L"Operation in progress; refreshing virtual machine status…", L"操作正在进行，正在刷新虚拟机状态…"},
        {L"WorkspaceActionFailed", L"Operation failed: ", L"操作失败："},

        {L"WorkspaceWcowUtilityVm", L"Windows container host…", L"Windows 容器宿主…"},
        {L"WorkspaceManagedContainers", L"Managed Windows containers", L"受管 Windows 容器"},
        {L"WorkspaceHostedContainers", L"Hosted Windows containers", L"托管 Windows 容器"},
        {L"WorkspaceContainerCredentialGuard", L"Container Credential Guard", L"容器凭据保护"},
        {L"WorkspaceManagedContainersUnavailable", L"Managed container options are unavailable. Refresh and try again.", L"暂时无法打开受管容器设置，请刷新后重试。"},
        {L"WorkspaceHostedContainersUnavailable", L"Hosted container management is unavailable. Refresh and try again.", L"暂时无法打开托管容器管理，请刷新后重试。"},
        {L"WorkspaceCredentialGuardUnavailable", L"Container Credential Guard management is unavailable.", L"暂时无法打开容器凭据保护管理。"},
        {L"WorkspaceLayersBackendUnavailable", L"This workspace does not support host storage layer management.", L"当前工作区不支持管理宿主存储层。"},

        {L"WorkspaceFolderShort", L"Folder", L"\u6587\u4ef6\u5939"},
        {L"WorkspaceRemoveShort", L"Remove", L"\u79fb\u9664"},
        {L"WorkspaceFolderCount", L"workspaces", L"\u4e2a\u5de5\u4f5c\u533a"},
        {L"WorkspaceConfigCount", L"configurations", L"\u4e2a\u865a\u62df\u673a\u914d\u7f6e"},
        {L"WorkspaceSelectMachine", L"Select a virtual machine", L"\u9009\u62e9\u4e00\u53f0\u865a\u62df\u673a"},
        {L"WorkspaceScanIncomplete", L"Some entries could not be scanned or the scan limit was reached. Choose a more specific workspace folder.", L"\u90e8\u5206\u9879\u76ee\u672a\u80fd\u626b\u63cf\u6216\u5df2\u8fbe\u5230\u626b\u63cf\u4e0a\u9650\uff0c\u8bf7\u9009\u62e9\u66f4\u5177\u4f53\u7684\u5de5\u4f5c\u533a\u76ee\u5f55\u3002"},
        {L"WorkspaceFolderUnavailable", L"The workspace folder is unavailable. Reconnect it or remove it from the library.", L"\u5de5\u4f5c\u533a\u76ee\u5f55\u4e0d\u53ef\u7528\u3002\u8bf7\u6062\u590d\u76ee\u5f55\u8fde\u63a5\uff0c\u6216\u5c06\u5176\u4ece\u7ba1\u7406\u5217\u8868\u79fb\u9664\u3002"},
        {L"WorkspaceFolderEmpty", L"This workspace has no .7b configurations. Add configurations to this folder, then refresh.", L"\u6b64\u5de5\u4f5c\u533a\u4e2d\u6ca1\u6709 .7b \u914d\u7f6e\u3002\u5c06\u914d\u7f6e\u653e\u5165\u76ee\u5f55\u540e\u5237\u65b0\u5373\u53ef\u3002"},
        {L"WorkspaceFolderTitle", L"Choose a folder containing virtual machine configurations", L"\u9009\u62e9\u5305\u542b\u865a\u62df\u673a\u914d\u7f6e\u7684\u5de5\u4f5c\u533a\u76ee\u5f55"},
        {L"WorkspaceFolderRemove", L"Remove this workspace from the library", L"\u4ece\u7ba1\u7406\u5217\u8868\u79fb\u9664\u6b64\u5de5\u4f5c\u533a"},
        {L"WorkspaceFolderAdd", L"Add workspace folder", L"\u6dfb\u52a0\u5de5\u4f5c\u533a\u76ee\u5f55"},
        {L"WorkspaceScopeChoose", L"Choose a workspace", L"\u9009\u62e9\u5de5\u4f5c\u533a"},
        {L"WorkspaceScopeRecent", L"All virtual machines", L"全部虚拟机"},
        {L"WorkspaceTitle", L"HCSBox \u2014 Virtual machines", L"HCSBox \u2014 \u865a\u62df\u673a"},
        {L"WorkspaceHeading", L"Your virtual machine library", L"\u865a\u62df\u673a\u7ba1\u7406"},
        {L"WorkspaceSubtitle", L"Pick up where you left off, or organize machines into a workspace.", L"\u7ee7\u7eed\u6700\u8fd1\u7684\u5de5\u4f5c\uff0c\u6216\u901a\u8fc7\u5de5\u4f5c\u533a\u76ee\u5f55\u7ec4\u7ec7\u865a\u62df\u673a\u3002"},
        {L"WorkspaceActions", L"Get started", L"\u5feb\u901f\u5f00\u59cb"},
        {L"WorkspaceHostNetwork", L"Host network manager", L"宿主网络管理"},
        {L"WorkspaceStarting", L"Starting", L"正在启动"},
        {L"WorkspaceRunning", L"Running", L"运行中"},
        {L"WorkspacePaused", L"Paused", L"已暂停"},
        {L"WorkspaceStopping", L"Stopping", L"正在停止"},
        {L"WorkspaceStopped", L"Stopped", L"已停止"},
        {L"WorkspaceStateUnknown", L"State unavailable", L"状态暂不可用"},
        {L"WorkspaceAutoAlways", L"Starts with Windows", L"随 Windows 启动"},
        {L"WorkspaceAutoResume", L"Resumes when previously running", L"恢复上次运行状态"},
        {L"WorkspaceRegistered", L"Service registered", L"已注册到服务"},
        {L"WorkspaceStop", L"Stop", L"停止"},
        {L"WorkspaceUseManagedPower", L"Use the selected virtual machine’s Connect or Power button.", L"请使用所选虚拟机的连接或电源按钮。"},
        {L"WorkspaceManagedNotVisible", L"This file belongs to a registered virtual machine. Clear the filter or switch to Recent to find its card.", L"此文件属于已注册虚拟机。请清除筛选或切换到最近使用以找到对应卡片。"},
        {L"WorkspaceRuntimePermission", L"Run HCSBox as administrator to refresh registered virtual machines.", L"请以管理员身份运行 HCSBox，再刷新已注册虚拟机。"},
        {L"WorkspaceActionTimeout", L"The action timed out and may already have been submitted. Check the VM state before retrying.", L"操作超时，请求可能已提交。请先核实虚拟机状态，再决定是否重试。"},
        {L"WorkspaceSnapshotUnavailable", L"The registered VM configuration could not be read.", L"无法读取已注册虚拟机的配置副本。"},
        {L"WorkspaceRuntimeTimeout", L"The runtime status query timed out. Refresh and try again.", L"运行时状态查询超时，请刷新后重试。"},
        {L"WorkspaceRuntimeServiceStopped", L"The runtime service is stopped.", L"运行时服务已停止。"},
        {L"WorkspaceRuntimeWorkerUnavailable", L"The worker is not ready or could not be contacted.", L"工作进程尚未就绪或无法连接。"},
        {L"WorkspaceRuntimeUnavailable", L"Some registered virtual machines could not be refreshed. Their state remains unconfirmed.", L"部分已注册虚拟机暂时无法刷新，其状态尚未确认。"},
        {L"WorkspaceApplyConfiguration", L"Apply saved configuration", L"应用已保存的配置"},
        {L"WorkspaceGuestFiles", L"Guest files", L"客体文件"},
        {L"WorkspaceLayers", L"Container storage layers", L"容器存储层"},
        {L"WorkspaceTools", L"Virtual disk tools", L"\u865a\u62df\u78c1\u76d8\u5de5\u5177"},
        {L"WorkspaceOpen", L"Open and start", L"\u6253\u5f00\u5e76\u542f\u52a8"},
        {L"WorkspaceNew", L"Create virtual machine", L"\u521b\u5efa\u865a\u62df\u673a"},
        {L"WorkspaceAdd", L"Add existing virtual machine", L"\u6dfb\u52a0\u73b0\u6709\u865a\u62df\u673a"},
        {L"WorkspaceBrowseSettings", L"Open settings file", L"\u6253\u5f00\u865a\u62df\u673a\u8bbe\u7f6e"},
        {L"WorkspaceCreateDisk", L"Create virtual disk", L"\u521b\u5efa\u865a\u62df\u78c1\u76d8"},
        {L"WorkspaceResizeDisk", L"Resize virtual disk", L"\u8c03\u6574\u78c1\u76d8\u5bb9\u91cf"},
        {L"WorkspaceCompactDisk", L"Compact virtual disk", L"\u538b\u7f29\u865a\u62df\u78c1\u76d8"},
        {L"WorkspaceRecent", L"Virtual machines", L"虚拟机"},
        {L"WorkspaceSearch", L"Search by name, OS or path", L"\u6309\u540d\u79f0\u3001\u7cfb\u7edf\u6216\u8def\u5f84\u641c\u7d22"},
        {L"WorkspaceRefresh", L"Refresh", L"\u5237\u65b0"},
        {L"WorkspaceClear", L"Clear history", L"\u6e05\u9664\u5386\u53f2\u8bb0\u5f55"},
        {L"WorkspaceStart", L"Start", L"\u542f\u52a8"},
        {L"WorkspaceConnect", L"Connect", L"连接"},
        {L"WorkspaceSettings", L"Settings", L"\u8bbe\u7f6e"},
        {L"WorkspaceFolder", L"Open folder", L"\u6253\u5f00\u6240\u5728\u6587\u4ef6\u5939"},
        {L"WorkspaceRemove", L"Remove from history", L"\u79fb\u9664\u5386\u53f2\u8bb0\u5f55"},
        {L"WorkspaceEmpty", L"No recent virtual machines. Create a new virtual machine or add an existing configuration to get started.", L"\u6682\u65e0\u6700\u8fd1\u4f7f\u7528\u7684\u865a\u62df\u673a\u3002\u53ef\u4ee5\u521b\u5efa\u865a\u62df\u673a\uff0c\u6216\u6dfb\u52a0\u5df2\u6709\u7684\u865a\u62df\u673a\u914d\u7f6e\u3002"},
        {L"WorkspaceNoMatches", L"No virtual machines match your search.", L"\u6ca1\u6709\u7b26\u5408\u641c\u7d22\u6761\u4ef6\u7684\u865a\u62df\u673a\u3002"},
        {L"WorkspaceLoading", L"Loading virtual machines\u2026", L"\u6b63\u5728\u52a0\u8f7d\u865a\u62df\u673a\u2026"},
        {L"WorkspaceReady", L"Select a virtual machine to start it or change its settings.", L"\u9009\u62e9\u4e00\u53f0\u865a\u62df\u673a\uff0c\u5373\u53ef\u542f\u52a8\u6216\u4fee\u6539\u8bbe\u7f6e\u3002"},
        {L"WorkspaceMissing", L"Configuration file unavailable", L"\u914d\u7f6e\u6587\u4ef6\u4e0d\u53ef\u7528"},
        {L"WorkspaceInvalid", L"Configuration could not be read", L"\u65e0\u6cd5\u8bfb\u53d6\u914d\u7f6e"},
        {L"WorkspaceUnknown", L"Other operating system", L"\u5176\u4ed6\u64cd\u4f5c\u7cfb\u7edf"},
        {L"WorkspaceCpu", L"vCPU", L"\u4e2a\u865a\u62df\u5904\u7406\u5668"},
        {L"WorkspaceMemory", L"MiB memory", L"MiB \u5185\u5b58"},
        {L"WorkspaceClearConfirm", L"Clear the list of recent virtual machines? Your virtual machine files will be kept.", L"\u6e05\u9664\u6700\u8fd1\u4f7f\u7528\u7684\u865a\u62df\u673a\u5217\u8868\uff1f\u865a\u62df\u673a\u6587\u4ef6\u5c06\u4e88\u4ee5\u4fdd\u7559\u3002"},
        {L"WorkspaceRemoved", L"Removed from the list. The virtual machine files are unchanged.", L"\u5df2\u4ece\u5217\u8868\u79fb\u9664\uff0c\u865a\u62df\u673a\u6587\u4ef6\u672a\u53d7\u5f71\u54cd\u3002"},
        {L"WorkspaceCleared", L"Recent workspace history cleared.", L"\u5df2\u6e05\u9664\u6700\u8fd1\u7684\u5de5\u4f5c\u533a\u5386\u53f2\u8bb0\u5f55\u3002"},
        {L"WorkspaceFileType", L"HCSBox virtual machine configuration", L"HCSBox \u865a\u62df\u673a\u914d\u7f6e"},
        {L"WorkspaceCannotRead", L"The selected virtual machine configuration could not be read. Verify the file location and try again.", L"\u65e0\u6cd5\u8bfb\u53d6\u6240\u9009\u865a\u62df\u673a\u914d\u7f6e\uff0c\u8bf7\u68c0\u67e5\u6587\u4ef6\u4f4d\u7f6e\u540e\u91cd\u8bd5\u3002"},
        {L"WorkspaceHistoryError", L"The recent workspace list could not be updated.", L"\u65e0\u6cd5\u66f4\u65b0\u6700\u8fd1\u7684\u5de5\u4f5c\u533a\u5217\u8868\u3002"},
    };

    winrt::hstring WelcomeText(std::wstring_view Key)
    {
        bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
        for (auto const& Entry : WelcomeStrings)
            if (Key == Entry.Key)
            {
                auto Fallback = Chinese ? Entry.Chinese : Entry.English;
                auto Resource = std::wstring(L"QuickStartPage/") + Entry.Key;
                auto Text = Mile::WinRT::GetLocalizedString(winrt::hstring(Resource), Fallback);
                return Text.empty() || std::wstring_view(Text.c_str()) == Resource ? winrt::hstring(Fallback) : Text;
            }
        return {};
    }

    struct WelcomeBinding { wchar_t const* Name; wchar_t const* Key; wchar_t const* Property; };
    constexpr WelcomeBinding WelcomeBindings[] = {
        {L"QuickStartWcowUtilityVmButton", L"WorkspaceWcowUtilityVm", L"Content"},
        {L"QuickStartWcowUtilityVmButton", L"WorkspaceWcowUtilityVm", L"Name"},
        {L"QuickStartManagedContainersButton", L"WorkspaceManagedContainers", L"Content"},
        {L"QuickStartManagedContainersButton", L"WorkspaceManagedContainers", L"Name"},
        {L"QuickStartHostedContainersButton", L"WorkspaceHostedContainers", L"Content"},
        {L"QuickStartHostedContainersButton", L"WorkspaceHostedContainers", L"Name"},
        {L"QuickStartContainerCredentialGuardButton", L"WorkspaceContainerCredentialGuard", L"Content"},
        {L"QuickStartContainerCredentialGuardButton", L"WorkspaceContainerCredentialGuard", L"Name"},

        {L"WorkspaceScopeBox", L"WorkspaceScopeChoose", L"Name"},
        {L"WorkspaceAddFolderButton", L"WorkspaceFolderAdd", L"Name"},
        {L"WorkspaceRemoveFolderButton", L"WorkspaceFolderRemove", L"Name"},
        {L"QuickStartCreateVirtualMachineButtonText", L"WorkspaceNew", L"Text"},
        {L"QuickStartCreateVirtualMachineButton", L"WorkspaceNew", L"Name"},
        {L"QuickStartLaunchVirtualMachineButtonText", L"WorkspaceOpen", L"Text"},
        {L"QuickStartLaunchVirtualMachineButton", L"WorkspaceOpen", L"Name"},
        {L"QuickStartAddWorkspaceButtonText", L"WorkspaceAdd", L"Text"},
        {L"QuickStartAddWorkspaceButton", L"WorkspaceAdd", L"Name"},
        {L"QuickStartVirtualMachineSettingsButtonText", L"WorkspaceBrowseSettings", L"Text"},
        {L"QuickStartVirtualMachineSettingsButton", L"WorkspaceBrowseSettings", L"Name"},
        {L"QuickStartHostNetworkButtonText", L"WorkspaceHostNetwork", L"Text"},
        {L"WorkspaceConnectButtonText", L"WorkspaceConnect", L"Text"},
        {L"WorkspaceConnectButton", L"WorkspaceConnect", L"Name"},
        {L"QuickStartGuestFilesButtonText", L"WorkspaceGuestFiles", L"Text"},
        {L"QuickStartGuestFilesButton", L"WorkspaceGuestFiles", L"Name"},
        {L"QuickStartLayersButtonText", L"WorkspaceLayers", L"Text"},
        {L"QuickStartLayersButton", L"WorkspaceLayers", L"Name"},
        {L"ToolsLabel", L"WorkspaceTools", L"Text"},
        {L"QuickStartCreateVirtualHardDiskButtonText", L"WorkspaceCreateDisk", L"Text"},
        {L"QuickStartCreateVirtualHardDiskButton", L"WorkspaceCreateDisk", L"Name"},
        {L"QuickStartResizeVirtualHardDiskButtonText", L"WorkspaceResizeDisk", L"Text"},
        {L"QuickStartResizeVirtualHardDiskButton", L"WorkspaceResizeDisk", L"Name"},
        {L"QuickStartCompactVirtualHardDiskButtonText", L"WorkspaceCompactDisk", L"Text"},
        {L"QuickStartCompactVirtualHardDiskButton", L"WorkspaceCompactDisk", L"Name"},
        {L"WorkspaceStartButtonText", L"WorkspaceStart", L"Text"},
        {L"WorkspaceStartButton", L"WorkspaceStart", L"Name"},
        {L"WorkspaceSettingsButtonText", L"WorkspaceSettings", L"Text"},
        {L"WorkspaceSettingsButton", L"WorkspaceSettings", L"Name"},
        {L"WorkspaceFolderButtonText", L"WorkspaceFolder", L"Text"},
        {L"WorkspaceFolderButton", L"WorkspaceFolder", L"Name"},
        {L"WorkspaceRemoveButtonText", L"WorkspaceRemove", L"Text"},
        {L"WorkspaceRemoveButton", L"WorkspaceRemove", L"Name"},
        {L"WorkspaceSearchBox", L"WorkspaceSearch", L"Placeholder"},
        {L"WelcomeHeading", L"WorkspaceHeading", L"Text"},
        {L"WelcomeSubtitle", L"WorkspaceSubtitle", L"Text"},
        {L"ActionsLabel", L"WorkspaceActions", L"Text"},
        {L"RecentLabel", L"WorkspaceRecent", L"Text"},
        {L"WorkspaceRefreshButton", L"WorkspaceRefresh", L"Name"},
        {L"WorkspaceClearButton", L"WorkspaceClear", L"Content"},
    };

    std::wstring Lowercase(std::wstring Text)
    {
        if (!Text.empty()) ::CharLowerBuffW(Text.data(), static_cast<DWORD>(Text.size()));
        return Text;
    }
}



namespace winrt::NanaBox
{
    using namespace ::NanaBox;
}

namespace winrt::NanaBox::implementation
{
    QuickStartPage::QuickStartPage(
        _In_ HWND WindowHandle,
        _Out_opt_ std::wstring* ConfigurationFilePath,
        std::wstring const& HistoryKey,
        std::function<void(std::wstring const&)> Launcher,
        std::function<std::string(std::string const&)> GuestFilesystemAction) :
        m_Launcher(std::move(Launcher)),
        m_GuestFilesystemAction(std::move(GuestFilesystemAction)),
        m_HistoryKey(HistoryKey.empty() ? ::NanaBox::WorkspaceHistory::DefaultKey : HistoryKey),
        m_WindowHandle(WindowHandle),
        m_ConfigurationFilePath(ConfigurationFilePath)
    {
        this->m_DefaultDesktopFilesystemBackend=HistoryKey.empty()&&!this->m_Launcher;
        ::SetWindowTextW(
            this->m_WindowHandle,
            ::WelcomeText(L"WorkspaceTitle").c_str());

        HICON ApplicationIconHandle = reinterpret_cast<HICON>(::LoadImageW(
            ::GetModuleHandleW(nullptr),
            MAKEINTRESOURCE(IDI_NANABOX),
            IMAGE_ICON,
            256,
            256,
            LR_SHARED));
        if (ApplicationIconHandle)
        {
            ::SendMessageW(
                this->m_WindowHandle,
                WM_SETICON,
                TRUE,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
            ::SendMessageW(
                this->m_WindowHandle,
                WM_SETICON,
                FALSE,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
        }
    }

    void QuickStartPage::InitializeComponent()
    {
        this->m_RenderedWorkspaceCards.reset();
        QuickStartPageT::InitializeComponent();
        using namespace winrt::Windows::UI::Xaml::Controls;
        using Automation = winrt::Windows::UI::Xaml::Automation::AutomationProperties;
        for (auto const& Binding : WelcomeBindings)
        {
            auto Control = this->FindName(Binding.Name);
            auto Text = ::WelcomeText(Binding.Key);
            std::wstring_view Property(Binding.Property);
            if (Property == L"Text")
            {
                if (auto Block = Control.try_as<TextBlock>()) Block.Text(Text);
            }
            else if (Property == L"Name")
            {
                if (auto Element = Control.try_as<winrt::Windows::UI::Xaml::DependencyObject>())
                {
                    Automation::SetName(Element, Text);
                    ToolTipService::SetToolTip(Element, winrt::box_value(Text));
                }
            }
            else if (Property == L"Content")
            {
                if (auto ButtonControl = Control.try_as<ContentControl>()) ButtonControl.Content(winrt::box_value(Text));
            }
            else if (Property == L"Placeholder")
            {
                if (auto Box = Control.try_as<TextBox>())
                {
                    Box.PlaceholderText(Text);
                    Automation::SetName(Box, Text);
                }
            }
        }
        this->SizeChanged([Weak = this->get_weak()](winrt::IInspectable const&, winrt::Windows::UI::Xaml::SizeChangedEventArgs const& Args)
        {
            if (auto Page = Weak.get())
            {
                auto Size = Args.NewSize();
                bool Compact = Size.Height < 620;
                auto Visibility = Compact ? winrt::Windows::UI::Xaml::Visibility::Collapsed
                    : winrt::Windows::UI::Xaml::Visibility::Visible;
                Page->WorkspaceSidebarColumn().Width(winrt::Windows::UI::Xaml::GridLengthHelper::FromPixels(
                    Size.Width < 720 ? 184 : 220));
                Page->WelcomeSidebar().Spacing(Compact ? 5 : 7);
                Page->WelcomeSidebar().Padding(Compact
                    ? winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(12, 10, 12, 10)
                    : winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(14, 16, 14, 16));
                Page->ActionsLabel().Visibility(Visibility);
                Page->ToolsLabel().Margin(winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(
                    4, Compact ? 8 : 22, 0, Compact ? 2 : 5));
                winrt::Windows::UI::Xaml::Controls::Button Actions[] = {
                    Page->QuickStartCreateVirtualMachineButton(), Page->QuickStartLaunchVirtualMachineButton(),
                    Page->QuickStartAddWorkspaceButton(), Page->QuickStartVirtualMachineSettingsButton(),
                    Page->QuickStartCreateVirtualHardDiskButton(), Page->QuickStartResizeVirtualHardDiskButton(),
                    Page->QuickStartCompactVirtualHardDiskButton(), Page->QuickStartHostNetworkButton(),
                    Page->QuickStartGuestFilesButton(), Page->QuickStartLayersButton()
                };
                for (auto const& Action : Actions) Action.MinHeight(Compact ? 32 : 36);
                Page->WelcomeWordmark().Visibility(Visibility);
                Page->WelcomeSubtitle().Visibility(Visibility);
                Page->WorkspaceSelectedName().Visibility(Visibility);
                Page->WorkspaceSummaryText().Visibility(Visibility);
                Page->WelcomeHeader().Padding(Compact
                    ? winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(20, 12, 20, 12)
                    : winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(24, 20, 24, 18));
                Page->WelcomeHeading().FontSize(Compact ? 22 : 25);
                Page->WorkspaceFolderButtonText().Text(::WelcomeText(Size.Width < 780
                    ? L"WorkspaceFolderShort" : L"WorkspaceFolder"));
                Page->WorkspaceRemoveButtonText().Text(::WelcomeText(Size.Width < 780
                    ? L"WorkspaceRemoveShort" : L"WorkspaceRemove"));
            }
        });
        this->ReloadWorkspaceScopes();
        this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceLoading"));
        this->WorkspaceEmptyText().Text(::WelcomeText(L"WorkspaceLoading"));
        this->UpdateWorkspaceActions();
        this->m_Timer = winrt::Windows::UI::Xaml::DispatcherTimer();
        this->m_Timer.Interval(std::chrono::milliseconds(750));
        this->m_Timer.Tick([Weak = this->get_weak()](winrt::IInspectable const&, winrt::IInspectable const&)
        {
            if (auto Page = Weak.get())
            {
                if (!::IsWindow(Page->m_WindowHandle))
                {
                    Page->m_Timer.Stop();
                    return;
                }
                if (::IsWindowEnabled(Page->m_WindowHandle) && Page->IsLoaded() && Page->CompleteWorkspaceAction()) return;
                if (Page->m_WorkspaceAction && !Page->m_WorkspaceAction->ResultReady() &&
                    ::GetTickCount64() - Page->m_WorkspaceActionStarted >= 30000)
                    Page->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceActionPending"));
                if (Page->m_SettingsThread && ::WaitForSingleObject(Page->m_SettingsThread.get(), 0) == WAIT_OBJECT_0)
                {
                    Page->m_SettingsThread.close();
                    Page->RefreshWorkspaces(true);
                }
                else if (::IsWindowEnabled(Page->m_WindowHandle))
                    Page->RefreshWorkspaces(false);
            }
        });
        this->m_Timer.Start();
        this->RefreshWorkspaces(true);
    }

    namespace
    {
        std::wstring DescribeWorkspaceDiagnostic(HRESULT result, std::wstring_view stage, std::wstring_view service)
        {
            SYSTEMTIME utc{};
            ::GetSystemTime(&utc);
            wchar_t receipt[64]{};
            swprintf_s(receipt, L"0x%08X · %04u-%02u-%02u %02u:%02u:%02u UTC",
                static_cast<unsigned>(result), static_cast<unsigned>(utc.wYear), static_cast<unsigned>(utc.wMonth),
                static_cast<unsigned>(utc.wDay), static_cast<unsigned>(utc.wHour), static_cast<unsigned>(utc.wMinute),
                static_cast<unsigned>(utc.wSecond));
            bool timeout = result == HRESULT_FROM_WIN32(ERROR_TIMEOUT) || result == HRESULT_FROM_WIN32(WAIT_TIMEOUT) ||
                result == HRESULT_FROM_WIN32(ERROR_SERVICE_REQUEST_TIMEOUT) || result == HRESULT_FROM_WIN32(ERROR_SEM_TIMEOUT);
            auto key = result == E_ACCESSDENIED && !::IsUserAnAdmin() ? L"WorkspaceRuntimePermission" :
                timeout && stage == L"WorkspaceAction" ? L"WorkspaceActionTimeout" :
                stage == L"SnapshotRead" ? L"WorkspaceSnapshotUnavailable" :
                timeout ? L"WorkspaceRuntimeTimeout" :
                result == HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE) ? L"WorkspaceRuntimeServiceStopped" :
                stage == L"WorkerUnavailable" || stage == L"WorkerStatus" ? L"WorkspaceRuntimeWorkerUnavailable" :
                stage == L"WorkspaceAction" ? L"WorkspaceActionFailed" : L"WorkspaceRuntimeUnavailable";
            return std::wstring(::WelcomeText(key).c_str()) + L" [" + std::wstring(stage) +
                (service.empty() ? L"" : L" · " + std::wstring(service)) + L" · " + receipt + L"]";
        }
    }

    QuickStartPage::~QuickStartPage()
    {
        try { if (this->m_Timer) this->m_Timer.Stop(); } catch (...) {}
    }

    void QuickStartPage::InvalidateWorkspaceObservations()
    {
        this->m_ServiceInventoryComplete = false;
        this->m_LastManagedRefresh = 0;
        if (::NanaBox::WorkspaceRefresh::InvalidateRuntimeObservations(this->m_Workspaces))
            this->RenderWorkspaces();
        else
            this->UpdateWorkspaceActions();
        this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceHistoryError"));
    }

    winrt::fire_and_forget QuickStartPage::RefreshWorkspaces(bool Force)
    {
        if (this->m_Refreshing)
        {
            this->m_RefreshPending = this->m_RefreshPending || Force;
            co_return;
        }
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        std::vector<std::wstring> Paths, Folders;
        try
        {
            Paths = ::NanaBox::WorkspaceHistory::Read(this->m_HistoryKey);
            Folders = ::NanaBox::WorkspaceCatalog::Read(this->m_HistoryKey);
        }
        catch (...)
        {
            this->InvalidateWorkspaceObservations();
            co_return;
        }
        bool FoldersChanged = Folders != this->m_FolderPaths;
        if (FoldersChanged)
        {
            // Selecting a scope forces a file refresh. Rebuilding the same
            // ComboBox items inside SelectionChanged invalidates the popup's
            // item generator. External catalog changes wait for the next tick
            // when the dropdown is closed as well.
            if (this->WorkspaceScopeBox().IsDropDownOpen()) co_return;
            this->m_FolderPaths = Folders;
            this->ReloadWorkspaceScopes();
        }
        if (!Force && !FoldersChanged &&
            Paths == this->m_HistoryPaths && ::GetTickCount64() - this->m_LastManagedRefresh < 5000) co_return;
        auto Scope = this->m_ActiveFolder;
        auto HistoryPaths = Paths;
        bool DiscoverManaged = this->m_DefaultDesktopFilesystemBackend;
        this->m_LastManagedRefresh = ::GetTickCount64();
        this->m_Refreshing = true;
        std::vector<Workspace> Records;
        bool Failed = false, ManagedUnavailable = false;
        std::wstring InventoryDiagnostic;
        ::NanaBox::WorkspaceRefresh::ServiceFailures ServiceFailures;
        ::NanaBox::WorkspaceRefresh::Observation Observation(
            WorkspaceActionReceipt::CompletionSignal(this->m_WorkspaceAction));
        auto ActionTargetId = this->m_WorkspaceActionId;
        auto ActionTargetServiceName = this->m_WorkspaceActionServiceName;
        auto ActionTargetRoot = this->m_WorkspaceActionServiceRoot;
        std::vector<std::wstring> ManagedConfigurationPaths;
        auto AddInventoryDiagnostic = [&](HRESULT result, std::wstring_view stage, std::wstring_view service = {})
        {
            auto diagnostic = DescribeWorkspaceDiagnostic(result, stage, service);
            ::OutputDebugStringW((L"NanaBox: " + diagnostic + L"\n").c_str());
            // Bound the page text while retaining individual failures in diagnostics.
            if (InventoryDiagnostic.empty()) InventoryDiagnostic = std::move(diagnostic);
        };
        auto CachedManaged = this->m_Workspaces;
        std::erase_if(CachedManaged, [](auto const& entry) { return !entry.Managed; });
        ::NanaBox::WorkspaceCatalog::Discovery Discovery;
        try
        {
            co_await winrt::resume_background();
            if (!Scope.empty())
            {
                Discovery = ::NanaBox::WorkspaceCatalog::Discover(Scope);
                Paths = Discovery.Paths;
            }
            for (auto const& Path : Paths)
            {
                Workspace Entry;
                Entry.Path = Path;
                Entry.Name = std::filesystem::path(Path).stem().wstring();
                if (Entry.Name.empty()) Entry.Name = Path;
                WIN32_FILE_ATTRIBUTE_DATA Attributes{};
                if (::GetFileAttributesExW(Path.c_str(), GetFileExInfoStandard, &Attributes) &&
                    !(Attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    Entry.Exists = true;
                    try
                    {
                        ULARGE_INTEGER Size{};
                        Size.HighPart = Attributes.nFileSizeHigh;
                        Size.LowPart = Attributes.nFileSizeLow;
                        if (Size.QuadPart > 64ull * 1024 * 1024) throw winrt::hresult_invalid_argument();
                        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
                        if (!Configuration.Name.empty()) Entry.Name = winrt::to_hstring(Configuration.Name).c_str();
                        Entry.Guest = Configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" :
                            Configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" : L"";
                        Entry.Processors = Configuration.ProcessorCount;
                        Entry.Memory = Configuration.MemorySize;
                        Entry.Valid = true;
                    }
                    catch (...) {}
                }
                Records.push_back(std::move(Entry));
            }
            if (DiscoverManaged)
            {
                try
                {
                auto live = nlohmann::json::array();
                try { live = ::NanaBox::RuntimePresence::Discover(); Observation.PresenceDiscovered = true; }
                catch (...)
                {
                    ManagedUnavailable = true;
                    AddInventoryDiagnostic(Mile::WinRT::ToHResultError().code(), L"ForegroundDiscovery");
                }
                for (auto const& runtime : live)
                {
                    auto path = winrt::to_hstring(runtime.at("ConfigurationPath").get<std::string>());
                    auto found = std::find_if(Records.begin(), Records.end(), [&](auto const& record)
                    { return ::NanaBox::WorkspaceHistory::SamePath(record.Path, path.c_str()); });
                    if (found == Records.end())
                    {
                        // Folder discovery defines membership; live discovery
                        // only decorates its existing configurations.
                        if (!Scope.empty()) continue;
                        Workspace entry;
                        entry.Path = path.c_str();
                        entry.Name = winrt::to_hstring(runtime.at("Name").get<std::string>()).c_str();
                        entry.Exists = ::GetFileAttributesW(entry.Path.c_str()) != INVALID_FILE_ATTRIBUTES;
                        entry.RuntimeState = runtime.at("State").get<std::string>();
                        entry.ForegroundRuntimeId = runtime.at("RuntimeId").get<std::string>();
                        entry.RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(runtime.value("RuntimeBuildIdentity", nlohmann::json(nullptr)));
                        try
                        {
                            auto configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(entry.Path));
                            entry.Guest = configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" :
                                configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" : L"";
                            entry.Processors = configuration.ProcessorCount;
                            entry.Memory = configuration.MemorySize;
                            entry.Valid = true;
                        }
                        catch (...) {}
                        Records.insert(Records.begin(), std::move(entry));
                    }
                    else { found->RuntimeState = runtime.at("State").get<std::string>();
                        found->ForegroundRuntimeId = runtime.at("RuntimeId").get<std::string>();
                        found->RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(runtime.value("RuntimeBuildIdentity", nlohmann::json(nullptr))); }
                }
                auto inventory = ::NanaBox::DiscoverRuntimeServiceMachines();
                ManagedUnavailable = ManagedUnavailable || !inventory.at("UnavailableServices").empty();
                for (auto const& name : inventory.at("UnavailableServices"))
                    ServiceFailures.ByService[winrt::to_hstring(name.get<std::string>()).c_str()] =
                        static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_NOT_READY));
                for (auto const& diagnostic : inventory.value("Diagnostics", nlohmann::json::array()))
                {
                    auto service = winrt::to_hstring(diagnostic.at("ServiceName").get<std::string>());
                    auto result = diagnostic.at("HResult").get<std::uint32_t>();
                    ServiceFailures.ByService[service.c_str()] = result;
                    AddInventoryDiagnostic(static_cast<HRESULT>(result), L"ServiceDiscovery", service.c_str());
                }
                for (auto const& machine : inventory.at("Machines"))
                {
                    Workspace entry;
                    entry.Managed = true;
                    entry.ManagedId = machine.at("Id").get<std::string>();
                    entry.Path = winrt::to_hstring(machine.at("SnapshotPath").get<std::string>()).c_str();
                    entry.ServiceName = winrt::to_hstring(machine.at("ServiceName").get<std::string>()).c_str();
                    entry.ServiceRoot = winrt::to_hstring(machine.at("Root").get<std::string>()).c_str();
                    entry.Name = winrt::to_hstring(machine.at("Name").get<std::string>()).c_str();
                    entry.RuntimeState = machine.at("State").get<std::string>();
                    if (entry.ManagedId == ActionTargetId && entry.ServiceName == ActionTargetServiceName &&
                        ::NanaBox::WorkspaceHistory::SamePath(entry.ServiceRoot, ActionTargetRoot))
                    {
                        Observation.ManagedTargetKnown = entry.RuntimeState != "Unknown";
                    }
                    entry.LastError = machine.value("LastError", std::string());
                    if (machine.contains("StateDiagnostic"))
                    {
                        auto const& diagnostic = machine.at("StateDiagnostic");
                        entry.RuntimeDiagnostic = DescribeWorkspaceDiagnostic(
                            static_cast<HRESULT>(diagnostic.at("HResult").get<std::uint32_t>()),
                            winrt::to_hstring(diagnostic.at("Stage").get<std::string>()).c_str(), entry.ServiceName);
                        if (diagnostic.contains("WorkerHResult"))
                            entry.RuntimeDiagnostic += L"\n" + DescribeWorkspaceDiagnostic(
                                static_cast<HRESULT>(diagnostic.at("WorkerHResult").get<std::uint32_t>()),
                                L"WorkerStatus", entry.ServiceName);
                    }
                    entry.PendingAction = machine.value("PendingAction", std::string());
                    entry.RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(machine.value("RuntimeBuildIdentity", nlohmann::json(nullptr)));
                    entry.StartPolicy = machine.at("Policy").value("StartAction", std::string("Nothing"));
                    auto source = winrt::to_hstring(machine.at("SourcePath").get<std::string>());
                    entry.SourcePath = source.c_str();
                    ManagedConfigurationPaths.push_back(entry.Path);
                    if (!entry.SourcePath.empty()) ManagedConfigurationPaths.push_back(entry.SourcePath);
                    auto InScope = [&](std::wstring const& path)
                    {
                        return std::any_of(Paths.begin(), Paths.end(), [&](auto const& member)
                        { return ::NanaBox::WorkspaceHistory::SamePath(member, path); });
                    };
                    if (!Scope.empty() && !InScope(entry.SourcePath) && !InScope(entry.Path)) continue;
                    std::erase_if(Records, [&](auto const& record)
                    { return !record.Managed && (::NanaBox::WorkspaceHistory::SamePath(record.Path, source.c_str()) || ::NanaBox::WorkspaceHistory::SamePath(record.Path, entry.Path)); });
                    try
                    {
                        auto snapshot = ::ReadAllTextFromUtf8TextFile(entry.Path);
                        entry.Exists = true;
                        auto configuration = ::NanaBox::DeserializeConfiguration(snapshot);
                        entry.Guest = configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" :
                            configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" : L"";
                        entry.Processors = configuration.ProcessorCount; entry.Memory = configuration.MemorySize;
                        entry.Valid = true;
                    }
                    catch (...)
                    {
                        auto result = Mile::WinRT::ToHResultError().code();
                        if (!entry.RuntimeDiagnostic.empty()) entry.RuntimeDiagnostic += L"\n";
                        entry.RuntimeDiagnostic += DescribeWorkspaceDiagnostic(result, L"SnapshotRead", entry.ServiceName);
                    }
                    Records.insert(Records.begin(), std::move(entry));
                }
                Observation.ServiceInventoryComplete = inventory.at("UnavailableServices").empty();
                }
                catch (...)
                {
                    ManagedUnavailable = true;
                    auto result = Mile::WinRT::ToHResultError().code();
                    ServiceFailures.Enumeration = static_cast<std::uint32_t>(result);
                    AddInventoryDiagnostic(result, L"ServiceDiscovery");
                }
                if (ManagedUnavailable)
                    for (auto entry : CachedManaged)
                    {
                        auto cause = ServiceFailures.CachedResult(entry.ServiceName);
                        if (!cause) continue;
                        if (!Scope.empty() && std::none_of(Paths.begin(), Paths.end(), [&](auto const& member)
                        { return ::NanaBox::WorkspaceHistory::SamePath(member, entry.SourcePath) ||
                            ::NanaBox::WorkspaceHistory::SamePath(member, entry.Path); })) continue;
                        bool present = std::any_of(Records.begin(), Records.end(), [&](auto const& current)
                        { return current.Managed && current.ManagedId == entry.ManagedId && current.ServiceName == entry.ServiceName && current.ServiceRoot == entry.ServiceRoot; });
                        if (!present)
                        {
                            std::erase_if(Records, [&](auto const& record)
                            { return !record.Managed && (::NanaBox::WorkspaceHistory::SamePath(record.Path, entry.SourcePath) ||
                                ::NanaBox::WorkspaceHistory::SamePath(record.Path, entry.Path)); });
                            entry.RuntimeState = "Unknown";
                            entry.RuntimeDiagnostic = DescribeWorkspaceDiagnostic(static_cast<HRESULT>(*cause),
                                L"CachedState", entry.ServiceName);
                            entry.RuntimeBuildDiagnostic = ::NanaBox::RuntimeBuild::Describe(nullptr);
                            Records.push_back(std::move(entry));
                        }
                    }
            }
        }
        catch (...) { Failed = true; }
        try
        {
            co_await Foreground;
            if (!::IsWindow(this->m_WindowHandle)) co_return;
            this->m_Refreshing = false;
            bool const refreshPending = std::exchange(this->m_RefreshPending, false);
            if (Scope != this->m_ActiveFolder)
            {
                this->RefreshWorkspaces(true);
                co_return;
            }
            if (Failed)
            {
                this->InvalidateWorkspaceObservations();
                if (refreshPending) this->RefreshWorkspaces(true);
                co_return;
            }
            this->m_HistoryPaths = HistoryPaths;
            auto SameWorkspace = [](Workspace const& Left, Workspace const& Right)
            {
                if (Left.Managed != Right.Managed) return false;
                if (Left.Managed)
                    return Left.ManagedId == Right.ManagedId && Left.ServiceName == Right.ServiceName &&
                        ::NanaBox::WorkspaceHistory::SamePath(Left.ServiceRoot, Right.ServiceRoot);
                return ::NanaBox::WorkspaceHistory::SamePath(Left.Path, Right.Path);
            };
            auto PreviousPath = this->SelectedWorkspacePath();
            // Resolve the current selection by exact prior identity. A reused
            // path or vanished record must not select an unrelated new VM.
            std::wstring SelectedPath;
            bool const ScopeChanged = Scope != this->m_LastRenderedScope;
            bool const InitialPopulation = ScopeChanged || !this->m_HasRenderedWorkspacePopulation;
            auto Selected = ::NanaBox::WorkspaceRefresh::FindUniqueMatch(
                this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& Entry)
                { return !PreviousPath.empty() && ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, PreviousPath); });
            if (Selected != this->m_Workspaces.end())
            {
                auto matchesIdentity = [&](auto const& Entry) { return SameWorkspace(*Selected, Entry); };
                auto Replacement = ::NanaBox::WorkspaceRefresh::FindUniqueMatch(Records.begin(), Records.end(), matchesIdentity);
                if (Replacement != Records.end()) SelectedPath = Replacement->Path;
                else if (!Selected->Managed && std::none_of(Records.begin(), Records.end(), matchesIdentity))
                {
                    auto matchesSource = [&](Workspace const& entry)
                    { return entry.Managed && !entry.SourcePath.empty() &&
                        ::NanaBox::WorkspaceHistory::SamePath(entry.SourcePath, Selected->Path); };
                    auto registered = ::NanaBox::WorkspaceRefresh::FindUniqueMatch(Records.begin(), Records.end(), matchesSource);
                    if (registered != Records.end()) SelectedPath = registered->Path;
                }
                if (!SelectedPath.empty() &&
                    ::NanaBox::WorkspaceRefresh::FindUniqueMatch(Records.begin(), Records.end(), [&](auto const& Entry)
                    { return ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, SelectedPath); }) == Records.end())
                    SelectedPath.clear();
            }
            auto StatePriority = [](Workspace const& Entry)
            {
                if (Entry.RuntimeState == "Running") return 0;
                if (Entry.RuntimeState == "Starting" || Entry.RuntimeState == "Stopping" ||
                    Entry.RuntimeState == "Paused") return 1;
                return 2;
            };
            auto PreviousPosition = [&](Workspace const& Entry)
            {
                return std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& Previous)
                { return SameWorkspace(Previous, Entry); }) - this->m_Workspaces.begin();
            };
            // Preserve the relative order of known machines within each state group,
            // even when runtime discovery returns them in a different order.
            std::stable_sort(Records.begin(), Records.end(), [&](auto const& Left, auto const& Right)
            {
                auto LeftPriority = StatePriority(Left), RightPriority = StatePriority(Right);
                if (LeftPriority != RightPriority) return LeftPriority < RightPriority;
                return PreviousPosition(Left) < PreviousPosition(Right);
            });
            this->m_ServiceInventoryComplete = Observation.ServiceInventoryComplete;
            this->m_ManagedConfigurationPaths = std::move(ManagedConfigurationPaths);
            this->m_Workspaces = std::move(Records);
            this->RenderWorkspaces(SelectedPath, InitialPopulation);
            this->m_LastRenderedScope = Scope;
            this->m_HasRenderedWorkspacePopulation = InitialPopulation
                ? !this->m_Workspaces.empty() : true;
            if (DiscoverManaged && Observation.MayRetire(
                WorkspaceActionReceipt::CompletionSignal(this->m_WorkspaceAction), this->m_WorkspaceActionManaged))
                this->m_WorkspaceAction.reset();
            if (Discovery.Unavailable) this->WorkspaceEmptyText().Text(::WelcomeText(L"WorkspaceFolderUnavailable"));
            auto Heading = Scope.empty() ? std::wstring(::WelcomeText(L"WorkspaceRecent").c_str()) :
                std::filesystem::path(Scope).filename().wstring();
            this->RecentLabel().Text(winrt::hstring(Heading.empty() ? Scope : Heading));
            auto Summary = std::to_wstring(this->m_Workspaces.size()) + L" " + ::WelcomeText(L"WorkspaceConfigCount").c_str() +
                L" · " + std::to_wstring(this->m_FolderPaths.size()) + L" " + ::WelcomeText(L"WorkspaceFolderCount").c_str();
            this->WorkspaceSummaryText().Text(winrt::hstring(Summary));
            auto const actionStatus = ::NanaBox::WorkspaceRefresh::ActionStatus(
                static_cast<bool>(this->m_WorkspaceAction),
                this->m_WorkspaceAction && this->m_WorkspaceAction->ResultReady());
            using VisibleAction = ::NanaBox::WorkspaceRefresh::VisibleAction;
            this->WorkspaceStatusText().Text(InventoryDiagnostic.empty() ?
                ::WelcomeText(Discovery.Unavailable ? L"WorkspaceFolderUnavailable" :
                    Discovery.Incomplete ? L"WorkspaceScanIncomplete" : ManagedUnavailable ? L"WorkspaceRuntimeUnavailable" :
                    actionStatus == VisibleAction::Submitting ? L"WorkspaceActionPending" :
                    actionStatus == VisibleAction::AwaitingObservation ? L"WorkspaceAwaitingObservation" : L"WorkspaceReady") :
                winrt::hstring(InventoryDiagnostic));
            this->UpdateWorkspaceActions();
            if (refreshPending) this->RefreshWorkspaces(true);
        }
        catch (...) { /* The window may close while a refresh is in progress. */ }
    }

    void QuickStartPage::ReloadWorkspaceScopes()
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        this->m_RebuildingScopes = true;
        auto Reset = Mile::ScopeExitTaskHandler([&]() { this->m_RebuildingScopes = false; });
        auto Items = this->WorkspaceScopeBox().Items();
        Items.Clear();
        ComboBoxItem Recent;
        Recent.Content(winrt::box_value(::WelcomeText(L"WorkspaceScopeRecent")));
        Recent.Tag(winrt::box_value(winrt::hstring()));
        winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Recent, L"WorkspaceScopeRecent");
        Items.Append(Recent);
        int Selected = 0;
        for (auto const& Folder : this->m_FolderPaths)
        {
            ComboBoxItem Item;
            auto Name = std::filesystem::path(Folder).filename().wstring();
            Item.Content(winrt::box_value(winrt::hstring(Name.empty() ? Folder : Name)));
            Item.Tag(winrt::box_value(winrt::hstring(Folder)));
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Item,
                winrt::hstring(L"WorkspaceScopeFolder" + std::to_wstring(Items.Size() - 1)));
            ToolTipService::SetToolTip(Item, winrt::box_value(winrt::hstring(Folder)));
            if (::NanaBox::WorkspaceHistory::SamePath(Folder, this->m_ActiveFolder))
                Selected = static_cast<int>(Items.Size());
            Items.Append(Item);
        }
        if (!Selected) this->m_ActiveFolder.clear();
        this->WorkspaceScopeBox().SelectedIndex(Selected);
        this->WorkspaceRemoveFolderButton().IsEnabled(Selected != 0);
    }

    void QuickStartPage::WorkspaceScopeChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (this->m_RebuildingScopes) return;
        auto Item = this->WorkspaceScopeBox().SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
        if (!Item) return;
        this->m_ActiveFolder = winrt::unbox_value<winrt::hstring>(Item.Tag()).c_str();
        this->WorkspaceRemoveFolderButton().IsEnabled(!this->m_ActiveFolder.empty());
        this->WorkspaceSearchBox().Text(L"");
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::AddWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            winrt::com_ptr<IFileOpenDialog> Dialog;
            winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(Dialog.put())));
            FILEOPENDIALOGOPTIONS Options{};
            winrt::check_hresult(Dialog->GetOptions(&Options));
            winrt::check_hresult(Dialog->SetOptions(Options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT));
            winrt::check_hresult(Dialog->SetTitle(::WelcomeText(L"WorkspaceFolderTitle").c_str()));
            auto Status = Dialog->Show(this->m_WindowHandle);
            if (Status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
            winrt::check_hresult(Status);
            winrt::com_ptr<IShellItem> Item;
            winrt::check_hresult(Dialog->GetResult(Item.put()));
            PWSTR Path = nullptr;
            winrt::check_hresult(Item->GetDisplayName(SIGDN_FILESYSPATH, &Path));
            auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Path); });
            ::NanaBox::WorkspaceCatalog::Add(Path, this->m_HistoryKey);
            this->m_ActiveFolder = ::NanaBox::WorkspaceCatalog::NormalizeFolder(Path);
            this->WorkspaceSearchBox().Text(L"");
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::RemoveWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (this->m_ActiveFolder.empty()) return;
        try
        {
            ::NanaBox::WorkspaceCatalog::Remove(this->m_ActiveFolder, this->m_HistoryKey);
            this->m_ActiveFolder.clear();
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::WorkspaceDoubleTapped(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs const&)
    {
        this->ConnectWorkspaceButtonClick(nullptr, nullptr);
    }

    std::wstring QuickStartPage::SelectedWorkspacePath()
    {
        auto List = this->WorkspaceList();
        if (!List) return {};
        auto Item = List.SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ListViewItem>();
        return Item ? std::wstring(winrt::unbox_value<winrt::hstring>(Item.Tag()).c_str()) : std::wstring();
    }

    void QuickStartPage::RenderWorkspaces(std::optional<std::wstring> const& SelectedPath, bool SelectFirstWhenMissing)
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        using Automation = winrt::Windows::UI::Xaml::Automation::AutomationProperties;
        if (!this->WorkspaceList() || !this->WorkspaceSearchBox() || !this->WorkspaceEmptyText()) return;
        auto Previous = SelectedPath ? *SelectedPath : this->SelectedWorkspacePath();
        if (!SelectFirstWhenMissing && !Previous.empty() &&
            ::NanaBox::WorkspaceRefresh::FindUniqueMatch(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& Entry)
            { return ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Previous); }) == this->m_Workspaces.end())
            Previous.clear();
        ::NanaBox::WorkspaceRefresh::WorkspaceCardView desired;
        desired.Query = this->WorkspaceSearchBox().Text().c_str();
        desired.Scope = this->m_ActiveFolder;
        desired.Language = ::GetUserDefaultUILanguage();
        auto Search = ::Lowercase(desired.Query);
        auto List = this->WorkspaceList();
        // Count the full population before applying the search filter; a
        // hidden matching path must still make its visible twin ambiguous.
        auto pathLess = [](std::wstring const& left, std::wstring const& right)
        {
            return ::CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        };
        std::map<std::wstring, std::size_t, decltype(pathLess)> pathCounts(pathLess);
        for (auto const& Entry : this->m_Workspaces) ++pathCounts[Entry.Path];
        int SelectedIndex = -1, FirstSelectableIndex = -1;
        for (auto const& Entry : this->m_Workspaces)
        {
            if (!Search.empty() && ::Lowercase(Entry.Name).find(Search) == std::wstring::npos &&
                ::Lowercase(Entry.Path).find(Search) == std::wstring::npos &&
                ::Lowercase(Entry.Guest).find(Search) == std::wstring::npos) continue;
            auto Index = desired.Cards.size();
            ::NanaBox::WorkspaceRefresh::WorkspaceCard card;
            card.Path = Entry.Path;
            card.Title = Entry.Name;
            card.Location = Entry.Managed ? Entry.SourcePath : Entry.Path;
            card.Selectable = !Entry.Path.empty() && pathCounts.at(Entry.Path) == 1;
            if (card.Selectable && FirstSelectableIndex < 0) FirstSelectableIndex = static_cast<int>(Index);
            card.AutomationId = L"RecentWorkspace" + std::to_wstring(Index);
            card.AutomationName = card.Title + L" — " + card.Location;
            card.Tooltip = card.Location;
            card.Icon = !Entry.Managed && Entry.RuntimeState.empty() ? L"\uE7F4" : Entry.RuntimeState == "Running" ? L"\uE768" :
                Entry.RuntimeState == "Paused" ? L"\uE769" : Entry.RuntimeState == "Stopped" ? L"\uE71A" : L"\uE9CE";
            auto& Description = card.Description;
            if (Entry.Valid)
            {
                Description = Entry.Guest.empty() ? std::wstring(::WelcomeText(L"WorkspaceUnknown").c_str()) : Entry.Guest;
                Description += L"  •  " + std::to_wstring(Entry.Processors) + L" " + ::WelcomeText(L"WorkspaceCpu").c_str();
                Description += L"  •  " + std::to_wstring(Entry.Memory) + L" " + ::WelcomeText(L"WorkspaceMemory").c_str();
            }
            else Description = ::WelcomeText(Entry.Exists ? L"WorkspaceInvalid" : L"WorkspaceMissing").c_str();
            if (!Entry.LastError.empty() && Entry.RuntimeState == "Stopped")
                card.Tooltip = Entry.SourcePath + L"\n" + ::WelcomeText(L"WorkspaceActionFailed").c_str() + winrt::to_hstring(Entry.LastError).c_str();
            if (Entry.Managed || !Entry.RuntimeState.empty())
            {
                auto key = Entry.RuntimeState == "Running" ? L"WorkspaceRunning" : Entry.RuntimeState == "Paused" ? L"WorkspacePaused" :
                    Entry.RuntimeState == "Starting" ? L"WorkspaceStarting" : Entry.RuntimeState == "Stopping" ? L"WorkspaceStopping" : Entry.RuntimeState == "Stopped" ? L"WorkspaceStopped" : L"WorkspaceStateUnknown";
                Description = std::wstring(::WelcomeText(key).c_str()) + L"  ·  " + Description;
                if (Entry.Managed) Description += L"  ·  " + std::wstring(::WelcomeText(Entry.StartPolicy == "Start" ? L"WorkspaceAutoAlways" :
                    Entry.StartPolicy == "StartIfRunning" ? L"WorkspaceAutoResume" : L"WorkspaceRegistered").c_str());
            }
            if (!card.Selectable)
            {
                auto ambiguity = ::WelcomeText(L"WorkspaceSelectionAmbiguous");
                Description += L"  ·  " + std::wstring(ambiguity.c_str());
                card.Tooltip = ambiguity.c_str();
                card.AutomationName = card.Title + L" — " + ambiguity.c_str();
            }
            if (card.Selectable && !Previous.empty() && ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Previous))
                SelectedIndex = static_cast<int>(Index);
            desired.Cards.push_back(std::move(card));
        }
        auto Count = desired.Cards.size();
        auto targetSelection = ::NanaBox::WorkspaceRefresh::RenderedSelectableSelection(Count, SelectedIndex, FirstSelectableIndex, SelectFirstWhenMissing);
        if (::NanaBox::WorkspaceRefresh::RequiresCardRebuild(this->m_RenderedWorkspaceCards, desired, List.Items().Size()))
        {
            // A failed/partial rebuild can never certify the old snapshot.
            this->m_RenderedWorkspaceCards.reset();
            List.Items().Clear();
            for (auto const& card : desired.Cards)
            {
                ListViewItem Item;
                Item.Tag(winrt::box_value(winrt::hstring(card.Path)));
                Item.IsEnabled(card.Selectable);
                Automation::SetAutomationId(Item, winrt::hstring(card.AutomationId));
                Automation::SetName(Item, winrt::hstring(card.AutomationName));
                ToolTipService::SetToolTip(Item, winrt::box_value(winrt::hstring(card.Tooltip)));
                Grid Row;
                Row.ColumnSpacing(12);
                ColumnDefinition IconColumn;
                IconColumn.Width(winrt::Windows::UI::Xaml::GridLengthHelper::FromPixels(32));
                Row.ColumnDefinitions().Append(IconColumn);
                Row.ColumnDefinitions().Append(ColumnDefinition());
                FontIcon Icon;
                Icon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
                Icon.Glyph(winrt::hstring(card.Icon));
                Icon.VerticalAlignment(winrt::Windows::UI::Xaml::VerticalAlignment::Top);
                Icon.Margin(winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(0, 4, 0, 0));
                Row.Children().Append(Icon);
                StackPanel Info;
                Info.Spacing(4);
                Grid::SetColumn(Info, 1);
                TextBlock Title;
                Title.Text(winrt::hstring(card.Title));
                Title.FontSize(16);
                Title.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
                Title.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
                Info.Children().Append(Title);
                TextBlock Meta;
                Meta.FontSize(13);
                Meta.Text(winrt::hstring(card.Description));
                Meta.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
                Info.Children().Append(Meta);
                TextBlock Location;
                Location.Text(winrt::hstring(card.Location));
                Location.FontSize(12);
                Location.Opacity(0.7);
                Location.TextTrimming(winrt::Windows::UI::Xaml::TextTrimming::CharacterEllipsis);
                Info.Children().Append(Location);
                Row.Children().Append(Info);
                Item.Content(Row);
                List.Items().Append(Item);
            }
            this->m_RenderedWorkspaceCards = std::move(desired);
        }
        if (::NanaBox::WorkspaceRefresh::RequiresSelectionUpdate(List.SelectedIndex(), targetSelection))
            List.SelectedIndex(targetSelection);
        this->WorkspaceEmptyText().Visibility(Count ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
        this->WorkspaceEmptyText().Text(::WelcomeText(this->m_Workspaces.empty() ? (this->m_ActiveFolder.empty() ? L"WorkspaceEmpty" : L"WorkspaceFolderEmpty") : L"WorkspaceNoMatches"));
        this->WorkspaceClearButton().IsEnabled(this->m_ActiveFolder.empty() && !this->m_HistoryPaths.empty());
        this->UpdateWorkspaceActions();
    }

    void QuickStartPage::UpdateWorkspaceActions()
    {
        if (!this->WorkspaceStartButton() || !this->WorkspaceSettingsButton() ||
            !this->WorkspaceFolderButton() || !this->WorkspaceRemoveButton() || !this->WorkspaceConnectButton()) return;
        auto Path = this->SelectedWorkspacePath();
        auto Found = ::NanaBox::WorkspaceRefresh::FindUniqueMatch(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& Entry) { return ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Path); });
        bool Selected = !Path.empty() && Found != this->m_Workspaces.end();
        bool Ambiguous = !Path.empty() && !Selected &&
            std::any_of(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& Entry) { return ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Path); });
        bool Valid = Selected && Found->Valid;
        bool Managed = Selected && Found->Managed;
        bool Stopped = Managed && Found->RuntimeState == "Stopped";
        bool Connect = Selected && (Found->RuntimeState == "Running" || Found->RuntimeState == "Paused");
        bool Busy = this->m_WorkspaceAction || (Managed && !Found->PendingAction.empty());
        this->WorkspaceStartButtonText().Text(::WelcomeText(Connect ? L"WorkspaceStop" : L"WorkspaceStart"));
        this->WorkspacePowerIcon().Glyph(Connect ? L"\uE71A" : L"\uE768");
        winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(this->WorkspaceStartButton(), ::WelcomeText(Connect ? L"WorkspaceStop" : L"WorkspaceStart"));
        this->WorkspaceConnectButton().IsEnabled(::NanaBox::WorkspaceRefresh::CanConnect(Valid, Busy,
            Selected ? std::string_view(Found->RuntimeState) : std::string_view{}));
        this->WorkspaceApplyConfigurationMenu().Text(::WelcomeText(L"WorkspaceApplyConfiguration"));
        this->WorkspaceApplyConfigurationMenu().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->WorkspaceApplyConfigurationMenu().IsEnabled(Stopped && Valid && !Busy);
        this->WorkspaceCloneMenu().Text(::NanaBox::CloneViewText(L"CloneMenu",L"Clone native VM…",L"克隆原生虚拟机…"));
        this->WorkspaceCloneMenu().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->WorkspaceCloneMenu().IsEnabled(Stopped && Valid && !Busy);
        this->WorkspaceDiagnosticsMenu().Text(::NanaBox::CloneViewText(L"DiagnosticsAdvancedMenu",L"Advanced diagnostics",L"高级诊断"));
        this->WorkspaceGuestCrashMenu().Text(::NanaBox::CloneViewText(L"DiagnosticsGuestCrashMenu",L"Guest crash diagnosis (NMI)…",L"客体崩溃诊断（NMI）…"));
        this->WorkspaceWerReportMenu().Text(::NanaBox::CloneViewText(L"DiagnosticsWerReportMenu",L"Retained crash report (WER)…",L"保留的崩溃报告（WER）…"));
        this->WorkspaceDiagnosticsMenu().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->WorkspaceDiagnosticsMenu().IsEnabled(Managed&&Valid);
        this->WorkspaceStartButton().IsEnabled(!Busy && Valid && (Connect ||
            (Managed ? Stopped && Found->PendingAction.empty() :
                Found->RuntimeState.empty() && this->m_ConfigurationFilePath != nullptr &&
                (!this->m_DefaultDesktopFilesystemBackend || this->m_ServiceInventoryComplete))));
        this->QuickStartCreateVirtualMachineButton().Style(
            winrt::Windows::UI::Xaml::Application::Current().Resources().Lookup(winrt::box_value(
                Valid && this->m_ConfigurationFilePath ? L"DefaultButtonStyle" : L"AccentButtonStyle"))
            .as<winrt::Windows::UI::Xaml::Style>());
        this->WorkspaceSettingsButton().IsEnabled(Valid && (!Managed || ::GetFileAttributesW(Found->SourcePath.c_str()) != INVALID_FILE_ATTRIBUTES));
        this->WorkspaceFolderButton().IsEnabled(Selected);
        this->WorkspaceRemoveButton().IsEnabled(Selected && !Managed && this->m_ActiveFolder.empty());
        this->WorkspaceRemoveButton().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
        this->WorkspaceSelectedName().Text(Selected ? winrt::hstring(Found->Name) : ::WelcomeText(L"WorkspaceSelectMachine"));
        std::wstring detail = Selected ? (Found->Managed ? Found->SourcePath : Found->Path) : std::wstring();
        std::wstring diagnostic;
        if (Ambiguous) diagnostic = ::WelcomeText(L"WorkspaceSelectionAmbiguous").c_str();
        else if (Selected && !Found->RuntimeDiagnostic.empty()) diagnostic = Found->RuntimeDiagnostic;
        else if (Selected && !Found->LastError.empty() && Found->RuntimeState == "Stopped")
            diagnostic = std::wstring(::WelcomeText(L"WorkspaceActionFailed").c_str()) + winrt::to_hstring(Found->LastError).c_str();
        else if (Selected && Found->RuntimeState == "Unknown")
            diagnostic = ::WelcomeText(L"WorkspaceSelectedStateUnavailable").c_str();
        else if (Managed && !Found->PendingAction.empty())
            diagnostic = ::WelcomeText(L"WorkspaceServiceActionQueued").c_str();
        else if (Valid && !Managed && Found->RuntimeState.empty() && this->m_DefaultDesktopFilesystemBackend &&
            !this->m_ServiceInventoryComplete)
            diagnostic = ::WelcomeText(L"WorkspaceStartInventoryBlocked").c_str();
        this->WorkspaceSelectedDetail().Text(winrt::hstring(diagnostic.empty() ? detail : diagnostic));
        winrt::Windows::UI::Xaml::Controls::ToolTipService::SetToolTip(this->WorkspaceSelectedDetail(), diagnostic.empty() ?
            winrt::Windows::Foundation::IInspectable(nullptr) : winrt::box_value(winrt::hstring(detail + L"\n" + diagnostic)));
    }

    std::wstring QuickStartPage::BrowseWorkspace()
    {
        auto Name = std::wstring(::WelcomeText(L"WorkspaceFileType").c_str()) + L" (*.7b)";
        COMDLG_FILTERSPEC Filter{ Name.c_str(), L"*.7b" };
        LPWSTR Path = nullptr;
        auto Result = ::ShowFileDialog(this->m_WindowHandle, FALSE, 1, &Filter,
            nullptr, nullptr, nullptr, &Path);
        if (Result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        winrt::check_hresult(Result);
        if (!Path) throw winrt::hresult_error(E_UNEXPECTED);
        auto Cleanup = Mile::ScopeExitTaskHandler([Path]() { ::CoTaskMemFree(Path); });
        return ::GetAbsolutePath(Path);
    }

    void QuickStartPage::LaunchWorkspace(std::wstring const& Path)
    {
        if (!this->m_ConfigurationFilePath || Path.empty()) return;
        auto selected = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return ::NanaBox::WorkspaceHistory::SamePath(entry.Path, Path); });
        if (selected != this->m_Workspaces.end() && (selected->RuntimeState == "Running" || selected->RuntimeState == "Paused"))
        {
            bool pending = this->m_WorkspaceAction || (selected->Managed && !selected->PendingAction.empty());
            if (!::NanaBox::WorkspaceRefresh::CanConnect(selected->Valid, pending, selected->RuntimeState))
            {
                this->WorkspaceStatusText().Text(::WelcomeText(pending ? L"WorkspaceActionPending" : L"WorkspaceConnectStateUnavailable"));
                return;
            }
            // A foreground runtime already owns a connection window. Reuse it.
            if (!selected->Managed)
                for (auto const& runtime : ::NanaBox::RuntimePresence::Discover())
                {
                    auto path = winrt::to_hstring(runtime.at("ConfigurationPath").get<std::string>());
                    if (!::NanaBox::WorkspaceHistory::SamePath(Path, path.c_str())) continue;
                    auto process = runtime.at("ProcessId").get<DWORD>();
                    if (runtime.contains("OwnerWindow"))
                    {
                        auto window = reinterpret_cast<HWND>(runtime.at("OwnerWindow").get<std::uintptr_t>());
                        DWORD windowProcess = 0; ::GetWindowThreadProcessId(window, &windowProcess);
                        wchar_t windowClass[80]{}; ::GetClassNameW(window, windowClass, 80);
                        if (!::IsWindow(window) || windowProcess != process || wcscmp(windowClass, L"NanaBoxMainWindow"))
                            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
                        ::ShowWindow(window, SW_RESTORE); ::SetForegroundWindow(window); return;
                    }
                    // Legacy owners do not publish a per-VM HWND. Only reuse a
                    // single unambiguous console, never another VM's window.
                    struct WindowSearch { DWORD Process; HWND Window = nullptr; unsigned Count = 0; } search{process};
                    ::EnumWindows([](HWND window, LPARAM parameter) -> BOOL
                    {
                        auto& search = *reinterpret_cast<WindowSearch*>(parameter); DWORD pid = 0;
                        ::GetWindowThreadProcessId(window, &pid); wchar_t name[80]{};
                        ::GetClassNameW(window, name, 80);
                        if (pid == search.Process && ::IsWindowVisible(window) && !wcscmp(name, L"NanaBoxMainWindow"))
                        { search.Window = window; ++search.Count; } return TRUE;
                    }, reinterpret_cast<LPARAM>(&search));
                    if (search.Count > 1)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME),
                            ::NanaBox::CloneViewText(L"WorkspaceAmbiguousForegroundOwner",
                                L"This older owner has multiple consoles. Select the matching VM window directly.",
                                L"\u6b64\u65e7\u7248\u672c\u6240\u6709\u8005\u6709\u591a\u4e2a\u63a7\u5236\u53f0\uff0c\u8bf7\u76f4\u63a5\u9009\u62e9\u5bf9\u5e94\u865a\u62df\u673a\u7a97\u53e3\u3002"));
                    if (search.Window) { ::ShowWindow(search.Window, SW_RESTORE); ::SetForegroundWindow(search.Window); return; }
                }
            auto image = ::GetCurrentProcessModulePath();
            auto command = ::QuoteCommandLineArgument(image) + L" --Connect " + ::QuoteCommandLineArgument(Path);
            STARTUPINFOW startup{}; startup.cb = sizeof(startup); PROCESS_INFORMATION child{};
            winrt::check_bool(::CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child));
            ::CloseHandle(child.hThread); ::CloseHandle(child.hProcess); return;
        }
        auto samePath = [&](std::wstring const& candidate)
        { return !candidate.empty() && ::NanaBox::WorkspaceHistory::SamePath(candidate, Path); };
        auto managed = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return entry.Managed && (samePath(entry.Path) || samePath(entry.SourcePath)); });
        if (managed != this->m_Workspaces.end())
        {
            // Browsing to either registered alias selects the managed card, not a second VM.
            this->RenderWorkspaces(managed->Path);
            if (samePath(this->SelectedWorkspacePath()) ||
                ::NanaBox::WorkspaceHistory::SamePath(managed->Path, this->SelectedWorkspacePath()))
                this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceUseManagedPower"));
            else this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceManagedNotVisible"));
            return;
        }
        if (std::any_of(this->m_ManagedConfigurationPaths.begin(), this->m_ManagedConfigurationPaths.end(), samePath))
        {
            this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceManagedNotVisible"));
            return;
        }
        if (this->m_DefaultDesktopFilesystemBackend && !this->m_ServiceInventoryComplete)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                ::WelcomeText(::IsUserAnAdmin() ? L"WorkspaceRuntimeUnavailable" : L"WorkspaceRuntimePermission"));

        if (selected != this->m_Workspaces.end() && selected->RuntimeState == "Unknown")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                ::WelcomeText(L"WorkspaceConnectStateUnavailable"));

        if (selected != this->m_Workspaces.end() &&
            !::NanaBox::WorkspaceRefresh::CanLaunchStandalone(selected->RuntimeState))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                ::WelcomeText(selected->RuntimeState == "Starting" || selected->RuntimeState == "Stopping"
                    ? L"WorkspaceConnectTransition" : L"WorkspaceConnectStateUnavailable"));

        auto identity = ::NanaBox::WorkspaceLaunchAdmission::Identity(Path);
        if (!this->m_LaunchAdmission.Acquire(identity)) return;
        bool retainAdmission = false;
        auto releaseAdmission = Mile::ScopeExitTaskHandler([&]()
        { if (!retainAdmission) this->m_LaunchAdmission.Release(identity); });
        // Validate again in case the file was moved after refreshing the list.
        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
        auto ownerMutex = ::NanaBox::RuntimeVmMutexName(Configuration.HcsIdentity.KernelName(Configuration.Name));
        ::NanaBox::WorkspaceHistory::TryRemember(Path, this->m_HistoryKey);
        if (this->m_Launcher) this->m_Launcher(Path);
        else
        {
            auto Image = ::GetCurrentProcessModulePath();
            auto Command = ::QuoteCommandLineArgument(Image) + L" " + ::QuoteCommandLineArgument(Path);
            STARTUPINFOW Startup{}; Startup.cb = sizeof(Startup);
            PROCESS_INFORMATION Child{};
            winrt::check_bool(::CreateProcessW(Image.c_str(), Command.data(), nullptr, nullptr,
                FALSE, 0, nullptr, nullptr, &Startup, &Child));
            ::CloseHandle(Child.hThread);
            this->m_LaunchAdmission.RetainChild(identity, winrt::handle(Child.hProcess), std::move(ownerMutex));
            retainAdmission = true;
        }
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::OpenWorkspaceSettings(std::wstring const& SelectedPath)
    {
        auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& entry)
            { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, SelectedPath); });
        auto Path = found == this->m_Workspaces.end() ? SelectedPath : found->SourcePath;
        if (Path.empty()) return;
        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
        ::NanaBox::WorkspaceHistory::TryRemember(Path, this->m_HistoryKey);
        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle, Path,
            winrt::to_hstring(Configuration.Name).c_str());
    }

    void QuickStartPage::WorkspaceSelectionChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        this->UpdateWorkspaceActions();
    }

    void QuickStartPage::WorkspaceSearchChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        this->RenderWorkspaces();
    }

    void QuickStartPage::RefreshWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::AddWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->BrowseWorkspace();
            if (Path.empty()) return;
            (void)::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
            ::NanaBox::WorkspaceHistory::Remember(Path, this->m_HistoryKey);
            this->m_ActiveFolder.clear();
            this->ReloadWorkspaceScopes();
            this->WorkspaceSearchBox().Text(L"");
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    namespace
    {
        winrt::fire_and_forget RunManagedWorkspaceAction(nlohmann::json Request,
            std::shared_ptr<::NanaBox::WorkspaceRefresh::ActionReceipt<winrt::hstring>> Receipt)
        {
            decltype(Receipt)::element_type::Result Reply;
            try
            {
                co_await winrt::resume_background();
                if (Request.contains("ForegroundShutdownPath"))
                    ::NanaBox::RuntimePresence::ShutdownForeground(winrt::to_hstring(Request.at("ForegroundShutdownPath").get<std::string>()).c_str(), Request.at("ExpectedRuntimeId").get<std::string>());
                else (void)::NanaBox::ExecuteRuntimeServiceAction(Request);
            }
            catch (...)
            {
                Reply.HResult = static_cast<std::int32_t>(E_FAIL);
                // Even if diagnostic formatting fails, publish the actual error
                // code (or a failure fallback) so the page isn't left busy.
                try
                {
                    auto Error = Mile::WinRT::ToHResultError();
                    Reply.HResult = static_cast<std::int32_t>(Error.code());
                    auto service = Request.value("ServiceName", std::string());
                    auto diagnostic = DescribeWorkspaceDiagnostic(static_cast<HRESULT>(Reply.HResult),
                        L"WorkspaceAction", winrt::to_hstring(service).c_str());
                    ::OutputDebugStringW((L"NanaBox: " + diagnostic + L"\n").c_str());
                    Reply.Description = winrt::hstring(std::wstring(Error.message().c_str()) + L"\n" + diagnostic);
                }
                catch (...) {}
            }
            // The timer consumes the result on the UI thread. No page reference
            // or dispatcher callback is needed for a finished worker.
            Receipt->Publish(std::move(Reply));
        }
    }

    bool QuickStartPage::BeginManagedWorkspaceAction(char const* Action, Workspace const& Entry,
        std::shared_ptr<WorkspaceActionReceipt> Receipt)
    {
        if (this->m_WorkspaceAction || (Entry.Managed && !Entry.PendingAction.empty()))
        {
            this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceActionPending"));
            return false;
        }
        if (!Receipt) Receipt = std::make_shared<WorkspaceActionReceipt>();
        auto Request = Entry.Managed ? nlohmann::json{{"Action", Action}, {"Root", winrt::to_string(Entry.ServiceRoot)},
            {"ServiceName", winrt::to_string(Entry.ServiceName)}, {"Id", Entry.ManagedId}} :
            nlohmann::json{{"ForegroundShutdownPath", winrt::to_string(Entry.Path)}, {"ExpectedRuntimeId", Entry.ForegroundRuntimeId}};
        bool submitted = false;
        auto resetOnSetupFailure = Mile::ScopeExitTaskHandler([&]()
        {
            if (!submitted) this->m_WorkspaceAction.reset();
        });
        this->m_WorkspaceAction = Receipt;
        this->m_WorkspaceActionManaged = Entry.Managed;
        this->m_WorkspaceActionId = Entry.ManagedId;
        this->m_WorkspaceActionServiceName = Entry.ServiceName;
        this->m_WorkspaceActionServiceRoot = Entry.ServiceRoot;
        this->m_WorkspaceActionStarted = ::GetTickCount64();
        this->UpdateWorkspaceActions();
        this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceActionPending"));
        RunManagedWorkspaceAction(std::move(Request), std::move(Receipt));
        submitted = true;
        return true;
    }

    bool QuickStartPage::CompleteWorkspaceAction() noexcept
    {
        try
        {
            auto receipt = this->m_WorkspaceAction;
            auto reply = receipt ? receipt->TryTakeResult() : nullptr;
            if (!reply) return false;
            auto result = static_cast<HRESULT>(reply->HResult);
            if (FAILED(result))
            {
                try { ::ShowErrorMessageDialog(this->m_WindowHandle, winrt::hresult_error(result, reply->Description)); }
                catch (...) {}
            }
            // Claim before opening the dialog, deliver before making the
            // receipt eligible for retirement. The dialog can pump timer ticks.
            receipt->MarkDelivered();
            if (::IsWindow(this->m_WindowHandle) && this->IsLoaded() && this->m_WorkspaceAction == receipt)
                this->RefreshWorkspaces(true);
            return true;
        }
        catch (...) { return false; }
    }

    void QuickStartPage::ReportWorkspaceActionError(bool Refresh) noexcept
    {
        try
        {
            auto Error = Mile::WinRT::ToHResultError();
            this->UpdateWorkspaceActions();
            ::ShowErrorMessageDialog(this->m_WindowHandle, Error);
            if (Refresh && ::IsWindow(this->m_WindowHandle) && this->IsLoaded()) this->RefreshWorkspaces(true);
        }
        catch (...) {}
    }

    void QuickStartPage::ConnectWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto path = this->SelectedWorkspacePath();
            auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& entry)
            { return ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
            bool selected = found != this->m_Workspaces.end();
            bool pending = this->m_WorkspaceAction || (selected && found->Managed && !found->PendingAction.empty());
            if (!selected || !::NanaBox::WorkspaceRefresh::CanConnect(found->Valid, pending, found->RuntimeState))
            {
                auto hint = pending ? L"WorkspaceActionPending" :
                    !selected || !found->Valid ? L"WorkspaceConnectStateUnavailable" :
                    found->RuntimeState == "Stopped" ? L"WorkspaceConnectStopped" :
                    found->RuntimeState == "Starting" || found->RuntimeState == "Stopping" ?
                        L"WorkspaceConnectTransition" : L"WorkspaceConnectStateUnavailable";
                this->WorkspaceStatusText().Text(::WelcomeText(hint));
                return;
            }
            this->LaunchWorkspace(path);
        }
        catch (...) { this->ReportWorkspaceActionError(true); }
    }

    void QuickStartPage::StartWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        bool RefreshOnError = false;
        try
        {
            if (!this->WorkspaceStartButton().IsEnabled()) return;
            auto path = this->SelectedWorkspacePath();
            auto running = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& entry)
            { return ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path) && (entry.RuntimeState == "Running" || entry.RuntimeState == "Paused"); });
            if (running != this->m_Workspaces.end())
            {
                this->StopWorkspaceButtonClick(nullptr, nullptr);
                return;
            }

            auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
            if (found == this->m_Workspaces.end())
            {
                RefreshOnError = true;
                this->LaunchWorkspace(path);
                return;
            }

            if (!found->Valid || found->RuntimeState != "Stopped" || !found->PendingAction.empty()) return;
            auto identity = ::NanaBox::WorkspaceLaunchAdmission::Identity(path);
            auto receipt = std::make_shared<WorkspaceActionReceipt>();
            if (!this->m_LaunchAdmission.Acquire(identity, WorkspaceActionReceipt::CompletionSignal(receipt))) return;
            try
            {
                RefreshOnError = true;
                this->WorkspaceStartButton().IsEnabled(false);
                if (!this->BeginManagedWorkspaceAction("Start", *found, std::move(receipt)))
                    this->m_LaunchAdmission.Release(identity);
            }
            catch (...)
            {
                // The worker never took ownership if setup failed here.
                this->m_LaunchAdmission.Release(identity);
                throw;
            }
        }
        catch (...) { this->ReportWorkspaceActionError(RefreshOnError); }
    }
    void QuickStartPage::RefreshWorkspaceConfigurationClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto path = this->SelectedWorkspacePath();
            auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
            if (found == this->m_Workspaces.end() || !this->WorkspaceApplyConfigurationMenu().IsEnabled()) return;
            this->WorkspaceApplyConfigurationMenu().IsEnabled(false);
            this->BeginManagedWorkspaceAction("RefreshConfiguration", *found);
        }
        catch (...) { this->ReportWorkspaceActionError(true); }
    }
    winrt::fire_and_forget QuickStartPage::CloneWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto path=this->SelectedWorkspacePath();
        auto found=std::find_if(this->m_Workspaces.begin(),this->m_Workspaces.end(),[&](auto const& entry)
        {return entry.Managed&&entry.Valid&&entry.RuntimeState=="Stopped"&&::NanaBox::WorkspaceHistory::SamePath(entry.Path,path);});
        if(found==this->m_Workspaces.end() || !this->WorkspaceCloneMenu().IsEnabled())co_return;
        auto entry=*found;this->WorkspaceCloneMenu().IsEnabled(false);
        try
        {
            ::NanaBox::HcsCloneViewOperations operations;
            operations.SourceId=entry.ManagedId;operations.SourceName=winrt::to_string(entry.Name);operations.SourceConfigurationPath=winrt::to_string(entry.SourcePath);
            operations.Execute=[entry](nlohmann::json request)
            {
                request["Id"]=entry.ManagedId;request["Root"]=winrt::to_string(entry.ServiceRoot);request["ServiceName"]=winrt::to_string(entry.ServiceName);
                return ::NanaBox::ExecuteRuntimeServiceAction(request);
            };
            co_await ::NanaBox::ShowHcsCloneManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(operations));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
        this->RefreshWorkspaces(true);
    }
    winrt::fire_and_forget QuickStartPage::WorkspaceDiagnosticsClick(winrt::IInspectable const& sender, winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto path=this->SelectedWorkspacePath();
        auto found=std::find_if(this->m_Workspaces.begin(),this->m_Workspaces.end(),[&](auto const& entry)
        {return entry.Managed&&entry.Valid&&::NanaBox::WorkspaceHistory::SamePath(entry.Path,path);});
        if(found==this->m_Workspaces.end())co_return;
        auto entry=*found;
        auto action=winrt::unbox_value<winrt::hstring>(sender.as<winrt::Windows::UI::Xaml::Controls::MenuFlyoutItem>().Tag());
        if(action!=L"GuestCrash"&&action!=L"WerReport")co_return;
        this->WorkspaceDiagnosticsMenu().IsEnabled(false);
        try
        {
            nlohmann::json scope={{"Root",winrt::to_string(entry.ServiceRoot)},{"ServiceName",winrt::to_string(entry.ServiceName)}};
            auto binding=std::make_shared<::NanaBox::HcsRuntimeDiagnosticsBinding>(std::move(scope),entry.ManagedId,
                [](nlohmann::json const& request){return ::NanaBox::ExecuteRuntimeServiceAction(request);});
            auto anchor=lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>();
            if(action==L"WerReport")co_await ::NanaBox::ShowHcsWerReportDiagnostics(anchor,::NanaBox::HcsRuntimeDiagnosticsBinding::WerOperations(binding));
            else co_await ::NanaBox::ShowGuestCrashDiagnostics(anchor,::NanaBox::HcsRuntimeDiagnosticsBinding::GuestCrashOperations(binding));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
        this->RefreshWorkspaces(true);
    }
    void QuickStartPage::StopWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto path = this->SelectedWorkspacePath();
            auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& entry) { return ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
            if (!this->WorkspaceStartButton().IsEnabled() || found == this->m_Workspaces.end() ||
                (found->RuntimeState != "Running" && found->RuntimeState != "Paused")) return;
            this->WorkspaceStartButton().IsEnabled(false);
            this->BeginManagedWorkspaceAction("Stop", *found);
        }
        catch (...) { this->ReportWorkspaceActionError(true); }
    }
    void QuickStartPage::WorkspaceSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->OpenWorkspaceSettings(this->SelectedWorkspacePath()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); this->RefreshWorkspaces(true); }
    }

    void QuickStartPage::WorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->SelectedWorkspacePath();
            auto managed = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, Path); });
            if (managed != this->m_Workspaces.end()) Path = managed->SourcePath;
            if (Path.empty()) return;
            auto Folder = std::filesystem::path(Path).parent_path();
            SHELLEXECUTEINFOW Info{};
            Info.cbSize = sizeof(Info);
            Info.hwnd = this->m_WindowHandle;
            Info.fMask = SEE_MASK_FLAG_NO_UI;
            Info.lpVerb = L"open";
            Info.lpFile = Folder.c_str();
            Info.nShow = SW_SHOWNORMAL;
            winrt::check_bool(::ShellExecuteExW(&Info));
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::RemoveWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->SelectedWorkspacePath();
            if (Path.empty()) return;
            ::NanaBox::WorkspaceHistory::Forget(Path, this->m_HistoryKey);
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    winrt::fire_and_forget QuickStartPage::ClearWorkspacesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        try
        {
            if ((co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, ::WelcomeText(L"WorkspaceClearConfirm").c_str(),
                L"HCSBox", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;
            ::NanaBox::WorkspaceHistory::Clear(this->m_HistoryKey);
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }


    void QuickStartPage::LaunchVirtualMachineButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->LaunchWorkspace(this->BrowseWorkspace()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::CreateVirtualMachineButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle);
    }

    void QuickStartPage::VirtualMachineSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->OpenWorkspaceSettings(this->BrowseWorkspace()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::CreateVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowNewVirtualHardDiskDialog(this->m_WindowHandle);
    }

    void QuickStartPage::ResizeVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowResizeVirtualHardDiskDialog(this->m_WindowHandle);
    }

    void QuickStartPage::CompactVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowCompactVirtualHardDiskDialog(this->m_WindowHandle);
    }

    winrt::fire_and_forget QuickStartPage::GuestFilesButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->QuickStartGuestFilesButton();if(!button.IsEnabled())co_return;
        button.IsEnabled(false);auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto custom=this->m_GuestFilesystemAction;
            if(!custom&&!this->m_DefaultDesktopFilesystemBackend)
                throw winrt::hresult_not_implemented(L"This embedded workspace has no desktop guest-file backend.");
            auto execute=[custom](nlohmann::json const& request)
            {return custom ? nlohmann::json::parse(custom(request.dump())) : ::NanaBox::ExecuteGuestFilesystemSessionAction(request);};
            co_await ::NanaBox::ShowGuestFilesystemCatalog(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(execute));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget QuickStartPage::WcowUtilityVmButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();
        try
        {
            if(!m_DefaultDesktopFilesystemBackend)throw winrt::hresult_not_implemented();
            co_await ::NanaBox::ShowWcowUtilityVmCreator(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>());
            this->RefreshWorkspaces(true);
        }
        catch(...){::ShowErrorMessageDialog(m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget QuickStartPage::LayersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime = this->get_strong();
        auto button = this->QuickStartLayersButton();
        if (!button.IsEnabled()) co_return;
        button.IsEnabled(false);
        auto enable = Mile::ScopeExitTaskHandler([button]() { button.IsEnabled(true); });
        try
        {
            if (!this->m_DefaultDesktopFilesystemBackend)
                throw winrt::hresult_not_implemented(::WelcomeText(L"WorkspaceLayersBackendUnavailable"));
            auto execute = [](nlohmann::json const& request)
            {
                auto action = winrt::to_hstring(request.at("Action").get<std::string>());
                return nlohmann::json::parse(winrt::to_string(::NanaBox::RunHostManagement(action, winrt::to_hstring(request.dump()))));
            };
            co_await ::NanaBox::ShowHcsLayerManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(), this->m_WindowHandle, execute);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }
    winrt::fire_and_forget QuickStartPage::ManagedContainersButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();
        try
        {
            if(!this->m_DefaultDesktopFilesystemBackend)throw winrt::hresult_not_implemented();
            co_await ::NanaBox::ShowManagedContainerOptions(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>());
        }
        catch(...){this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceManagedContainersUnavailable"));}
    }
    winrt::fire_and_forget QuickStartPage::HostedContainersButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();
        try
        {
            if(!this->m_DefaultDesktopFilesystemBackend)throw winrt::hresult_not_implemented();
            co_await ::NanaBox::HostedSystems::ShowHostedContainers(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>());
        }
        catch(...){this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceHostedContainersUnavailable"));}
    }
    winrt::fire_and_forget QuickStartPage::ContainerCredentialGuardButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();
        try
        {
            if(!this->m_DefaultDesktopFilesystemBackend)throw winrt::hresult_not_implemented();
            co_await ::NanaBox::ShowContainerCredentialGuardManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>());
        }
        catch(...){::ShowMessageDialog(this->m_WindowHandle,::WelcomeText(L"WorkspaceContainerCredentialGuard").c_str(),::WelcomeText(L"WorkspaceCredentialGuardUnavailable").c_str());}
    }
    void QuickStartPage::HostNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle, {}, {}, nullptr, true);
    }

}
