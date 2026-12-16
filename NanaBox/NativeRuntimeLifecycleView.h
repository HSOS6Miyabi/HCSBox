// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeService.h"
#include "RuntimeServicePreflight.h"
#include "HcsCloneManagerView.h"
#include "HcsRuntimeDiagnosticsBinding.h"
#include "Utils.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <functional>
#include <memory>
#include <filesystem>

namespace NanaBox
{
class NativeRuntimeLifecycleView : public std::enable_shared_from_this<NativeRuntimeLifecycleView>
{
    using Json=nlohmann::json;
    using Panel=winrt::Windows::UI::Xaml::Controls::StackPanel;
    using Combo=winrt::Windows::UI::Xaml::Controls::ComboBox;
    using Button=winrt::Windows::UI::Xaml::Controls::Button;
    using TextBox=winrt::Windows::UI::Xaml::Controls::TextBox;
    using TextBlock=winrt::Windows::UI::Xaml::Controls::TextBlock;
    Combo Start,Stop;TextBox Delay,Timeout;
    winrt::Windows::UI::Xaml::Controls::CheckBox Force;
    Button Save,Refresh,Service,Remove,Upgrade;
    TextBlock Status,Result,ServiceError,ServiceStatus,MemoryStatus;
    Json Scope={{"ServiceName","NanaBox.Runtime"}}, ServiceEvidence;
    RuntimeServicePreflight::Actions ServiceActions;
    std::uint64_t ServiceReview = 0;
    std::string Id,State,Source,Name;
    std::wstring Configuration;
    std::function<Json(Json const&)> Execute;
    bool Chinese=false,Busy=false,Closed=false,Unknown=false,RemovalPending=false;
    wchar_t const* Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
    static void Identify(winrt::Windows::UI::Xaml::DependencyObject const& control,wchar_t const* id)
    {winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(control,id);}
    TextBlock Label(wchar_t const* en,wchar_t const* zh,bool heading=false)
    {
        TextBlock value;value.Text(Text(en,zh));value.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        if(heading){value.FontSize(17);value.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());}else value.Opacity(0.75);
        return value;
    }
    static void Choice(Combo const& combo,wchar_t const* value,wchar_t const* label)
    {winrt::Windows::UI::Xaml::Controls::ComboBoxItem item;item.Tag(winrt::box_value(value));item.Content(winrt::box_value(label));combo.Items().Append(item);}
    static std::string Selected(Combo const& combo)
    {return winrt::to_string(winrt::unbox_value<winrt::hstring>(combo.SelectedItem().as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag()));}
    std::uint64_t Number(TextBox const& box,std::uint64_t minimum,std::uint64_t maximum)
    {
        auto text=winrt::to_string(box.Text());if(text.empty()||text.size()>5)throw winrt::hresult_invalid_argument(Text(L"Enter a number within the displayed range.",L"请输入显示范围内的数值。"));
        std::uint64_t result=0;for(char ch:text){if(ch<'0'||ch>'9')throw winrt::hresult_invalid_argument(Text(L"Enter a whole number.",L"请输入整数。"));result=result*10+static_cast<unsigned>(ch-'0');}
        if(result<minimum||result>maximum)throw winrt::hresult_invalid_argument(Text(L"Enter a number within the displayed range.",L"请输入显示范围内的数值。"));return result;
    }
    static void Caption(Button const& button,wchar_t glyph,winrt::hstring const& label)
    {
        namespace C=winrt::Windows::UI::Xaml::Controls;Panel row;row.Orientation(C::Orientation::Horizontal);row.Spacing(8);
        C::FontIcon icon;icon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));icon.Glyph(winrt::hstring(std::wstring(1,glyph)));icon.FontSize(15);
        TextBlock text;text.Text(label);row.Children().Append(icon);row.Children().Append(text);button.Content(row);button.MinHeight(36);
        winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(button,label);
    }
    void Buttons()
    {
        Save.IsEnabled(!Busy&&!Closed&&!Unknown&&!RemovalPending);Refresh.IsEnabled(!Busy&&!Closed);
        Service.IsEnabled(!Busy&&!Closed&&ServiceActions.Install);Upgrade.IsEnabled(!Busy&&!Closed&&ServiceActions.Upgrade);
        Remove.IsEnabled(!Busy&&!Closed&&!Id.empty()&&!RemovalPending&&State=="Stopped");
        Start.IsEnabled(!Busy&&!RemovalPending);Stop.IsEnabled(!Busy&&!RemovalPending);Delay.IsEnabled(!Busy&&!RemovalPending);Timeout.IsEnabled(!Busy&&!RemovalPending);Force.IsEnabled(!Busy&&!RemovalPending);
        Caption(Save,L'\xE74E',Text(Id.empty()?L"Register and save policy":L"Save lifecycle policy",Id.empty()?L"注册并保存策略":L"保存启动与关闭策略"));
    }
    static Json FindService(Json const& inventory, Json const& scope)
    {
        Json match;
        auto const& services = inventory.at("Services");
        if (!services.is_array() || !inventory.at("UnavailableServices").is_array())
            throw winrt::hresult_invalid_argument();
        for (auto const& item : services)
        {
            if (item.at("ServiceName") != scope.at("ServiceName") ||
                (scope.contains("Root") && item.at("Root") != scope.at("Root"))) continue;
            if (!match.is_null()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
            match = item;
        }
        return match;
    }
    void FillService(Json const& inventory)
    {
        ++ServiceReview;
        ServiceEvidence = nullptr;
        ServiceActions = {};
        ServiceStatus.Text(Text(L"Service registration could not be verified.",L"暂时无法验证服务登记。"));
        if (!inventory.contains("Services") || !inventory.at("Services").is_array() ||
            !inventory.contains("UnavailableServices") || !inventory.at("UnavailableServices").is_array()) return;
        const bool complete = inventory.at("UnavailableServices").empty();
        if (Id.empty() && !complete) return;
        auto item = FindService(inventory, Scope);
        if (item.is_null())
        {
            if (Id.empty() && complete)
            {
                ServiceActions = RuntimeServicePreflight::Allowed(true, false, {}, false);
                ServiceStatus.Text(Text(L"NanaBox.Runtime is not installed.",L"尚未安装 NanaBox.Runtime。"));
            }
            return;
        }
        auto state = item.at("State").get<std::string>();
        const bool match = item.at("LiveImageMatches") == true;
        if (item.at("ConfiguredHost").get<std::string>().empty()) return;
        ServiceActions = RuntimeServicePreflight::Allowed(complete, true, state, match);
        ServiceEvidence = item;
        auto detail = std::wstring(winrt::to_hstring(item.at("ServiceName").get<std::string>()).c_str()) + L" · " +
            (state == "Running" ? Text(L"Running",L"运行中") : state == "Stopped" ?
                Text(L"Stopped",L"已停止") : Text(L"Transitioning",L"状态变化中"));
        detail += L" · " + std::wstring(winrt::to_hstring(item.at("ConfiguredHost").get<std::string>()).c_str());
        detail += L"\n" + std::wstring(Text(L"Registered virtual machines: ",L"登记的虚拟机：")) +
            std::to_wstring(item.at("RegisteredCount").get<std::size_t>());
        auto const& build = item.at("LiveBuildIdentity");
        if (match && build.is_object())
        {
            auto label = build.value("Version", std::string());
            auto id = build.value("BuildId", Json(nullptr));
            if (id.is_string()) label += " / " + id.get<std::string>().substr(0, 12);
            if (!label.empty()) detail += L"\n" + std::wstring(Text(L"Running supervisor build: ",L"当前运行的服务构建：")) +
                std::wstring(winrt::to_hstring(label).c_str());
        }
        else if (state == "Running" && !match)
            detail += L"\n" + std::wstring(Text(L"Could not verify that the running supervisor matches the service registration.",
                L"无法确认运行中的服务进程与登记的程序一致。"));
        ServiceStatus.Text(winrt::hstring(detail));
    }
    static Json FindMachine(Json const& inventory,std::wstring const& configuration)
    {
        Json match;
        for(auto const& item:inventory.at("Machines"))
        {
            auto source=::GetAbsolutePath(winrt::to_hstring(item.at("SourcePath").get<std::string>()).c_str());
            auto snapshot=::GetAbsolutePath(winrt::to_hstring(item.at("SnapshotPath").get<std::string>()).c_str());
            if(::_wcsicmp(source.c_str(),configuration.c_str())&&::_wcsicmp(snapshot.c_str(),configuration.c_str()))continue;
            if(!match.is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME),L"More than one service registration matches this configuration.");
            match=item;
        }
        return match;
    }
    void Fill(Json const& inventory)
    {
        auto match=FindMachine(inventory,Configuration);
        Id.clear();State.clear();Name.clear();Unknown=false;RemovalPending=false;
        Scope={{"ServiceName","NanaBox.Runtime"}};Source=winrt::to_string(Configuration);
        ServiceError.Text(L"");ServiceError.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);
        if(!match.is_null())
        {
            Id=match.at("Id").get<std::string>();State=match.value("State",std::string("Unknown"));RemovalPending=match.value("PendingAction",std::string())=="Unregister";
            Scope={{"ServiceName",match.at("ServiceName")},{"Root",match.at("Root")}};Source=match.at("SourcePath").get<std::string>();
            Name=match.value("Name",std::string());
            auto lastError=match.value("LastError",std::string());
            if(!lastError.empty())
            {
                ServiceError.Text(winrt::hstring(Text(L"Last service error: ",L"上次服务错误："))+winrt::to_hstring(lastError));
                ServiceError.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);
            }
            auto policy=match.at("Policy");auto start=policy.value("StartAction",std::string("Nothing"));auto stop=policy.value("StopAction",std::string("Shutdown"));
            Start.SelectedIndex(start=="Start"?2:start=="StartIfRunning"?1:0);Stop.SelectedIndex(stop=="Save"?1:stop=="TurnOff"?2:0);
            Delay.Text(winrt::to_hstring(policy.value("StartDelaySeconds",0u)));Timeout.Text(winrt::to_hstring(policy.value("StopTimeoutSeconds",120u)));Force.IsChecked(policy.value("ForceOnTimeout",false));
            auto phase=State=="Running"?Text(L"Running",L"运行中"):State=="Stopped"?Text(L"Stopped",L"已停止"):State=="Paused"?Text(L"Paused",L"已暂停"):Text(L"Transitioning or unavailable",L"状态变化中或暂不可用");
            if(RemovalPending)phase=Text(L"Removing registration",L"正在移除登记");
            Status.Text(winrt::hstring(Text(L"Registered with ",L"已注册到 "))+winrt::to_hstring(match.at("ServiceName").get<std::string>())+L" · "+phase);
        }
        else
        {
            Unknown=!inventory.value("UnavailableServices",Json::array()).empty();
            Status.Text(Text(Unknown?L"Some services are unavailable; refresh before registering this VM.":L"This saved configuration is not registered for host-managed startup.",Unknown?L"部分服务暂不可用，请刷新确认后再注册此虚拟机。":L"此已保存配置尚未注册宿主机自动启动。"));
        }
        FillService(inventory);
        Buttons();
    }
    winrt::fire_and_forget Run(std::string action)
    {
        if(Busy||Closed)co_return;auto lifetime=shared_from_this();auto ui=winrt::apartment_context();
        const bool serviceChange = action == "Install" || action == "Upgrade";
        if ((action == "Install" && !ServiceActions.Install) || (action == "Upgrade" && !ServiceActions.Upgrade)) co_return;
        Json request=Scope;auto memoryScope=Scope;auto memoryId=Id;
        auto reviewedService = ServiceEvidence;
        auto reviewedConfiguration = Configuration;
        try
        {
            if(action=="Save")
            {
                request["Action"]=Id.empty()?"Register":"Policy";
                request["Policy"]={{"StartAction",Selected(Start)},{"StopAction",Selected(Stop)},
                    {"StartDelaySeconds",Number(Delay,0,86400)},{"StopTimeoutSeconds",Number(Timeout,1,600)},
                    {"ForceOnTimeout",static_cast<bool>(Force.IsChecked())&&Force.IsChecked().Value()}};
                if(Id.empty())request["ConfigurationPath"]=Source;else request["Id"]=Id;
            }
            else {request["Action"]=action;if(action=="Upgrade")request["Confirmed"]=true;if(action=="Unregister")request["Id"]=Id;}
        }
        catch(...){Result.Text(winrt::hresult_error(winrt::to_hresult()).message());co_return;}
        Busy=true;++ServiceReview;ServiceActions={};Buttons();Result.Text(Text(L"Working…",L"正在处理…"));winrt::hstring error;
        try
        {
            co_await winrt::resume_background();
            if (serviceChange)
            {
                auto current = Execute({{"Action","Discover"}});
                auto machine = FindMachine(current, reviewedConfiguration);
                const bool sameBinding = machine.is_null() ? memoryId.empty() && current.at("UnavailableServices").empty() :
                    machine.at("Id") == memoryId && machine.at("ServiceName") == memoryScope.at("ServiceName") &&
                    memoryScope.contains("Root") && machine.at("Root") == memoryScope.at("Root");
                if (!current.value("Success",false) || !sameBinding || FindService(current, memoryScope) != reviewedService)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                        Text(L"The reviewed service changed. Refresh before continuing.",
                            L"已核对的运行服务发生变化，请刷新后继续。"));
            }
            if(action!="Refresh")
            {
                auto result=Execute(request);if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"The runtime service operation failed.");
            }
            auto inventory=Execute({{"Action","Discover"}});if(!inventory.value("Success",false))throw winrt::hresult_error(E_FAIL,L"Runtime service discovery failed.");
            Json memory;std::string memoryError;
            if(!memoryId.empty())
            {
                try {auto query=memoryScope;query["Action"]="GuestRuntimeStatus";query["Id"]=memoryId;
                    auto current=Execute(query);if(current.value("Success",false)&&current.contains("DynamicMemory"))memory=current.at("DynamicMemory");}
                catch(std::exception const& failure){memoryError=failure.what();}
                catch(...){memoryError="Runtime memory status unavailable";}
            }
            co_await ui;if(!Closed){Fill(inventory);
                MemoryStatus.Text(Text(L"Refresh status to read the running VM's memory controller.",L"刷新状态以读取运行中虚拟机的内存调节状态。"));
                if(Id==memoryId&&!memory.is_null())
                {
                    auto enabled=memory.value("Enabled",false);
                    std::wstring description=Text(enabled?L"Automatic adjustment enabled":L"Automatic adjustment disabled",enabled?L"已启用自动调节":L"未启用自动调节");
                    auto state=memory.value("State",std::string());
                    if(!state.empty())description+=L" · "+std::wstring(winrt::to_hstring(state));
                    auto appendMiB=[&](char const* key,wchar_t const* en,wchar_t const* zh)
                    {if(memory.contains(key)&&memory.at(key).is_number_unsigned())description+=L"\n"+std::wstring(Text(en,zh))+std::to_wstring(memory.at(key).get<std::uint64_t>())+L" MiB";};
                    if(memory.contains("AssignedMiB")&&memory.at("AssignedMiB").is_number_unsigned())
                    {
                        appendMiB("AssignedMiB",L"Last HCS assignment observed: ",L"最近一次 HCS 观测到的分配量：");
                        auto evidence=memory.find("AssignmentEvidence");
                        if(evidence!=memory.end()&&evidence->is_object()&&evidence->contains("AgeSeconds")&&
                            evidence->at("AgeSeconds").is_number_unsigned())
                            description+=L" ("+std::to_wstring(evidence->at("AgeSeconds").get<std::uint64_t>())+
                                Text(L" s old when refreshed)",L" 秒前观测，按刷新时计)");
                        else description+=Text(L" (observation age unknown)",L"（观测时间未知）");
                    }
                    else description+=Text(L"\nNo settled HCS memory assignment observed.",L"\n尚未观测到稳定的 HCS 内存分配。");
                    appendMiB("PendingTargetMiB",L"Requested but not confirmed: ",L"已请求但尚未确认：");
                    auto lastError=memory.value("LastError",std::string());if(!lastError.empty())description+=L"\n"+std::wstring(Text(L"Last result: ",L"上次结果："))+std::wstring(winrt::to_hstring(lastError));
                    MemoryStatus.Text(winrt::hstring(description));
                }
                else if(Id==memoryId&&!memoryError.empty())MemoryStatus.Text(winrt::to_hstring(memoryError));Result.Text(action=="Unregister"?Text(L"Removal requested. Refresh until this VM is no longer registered.",L"已请求移除登记，请刷新至此虚拟机不再显示为已注册。"):Text(L"Ready.",L"已就绪。"));}
        }
        catch(winrt::hresult_error const& failure){error=failure.message();}catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        co_await ui;if(!Closed){Busy=false;if(!error.empty()){Unknown=true;ServiceActions={};ServiceEvidence=nullptr;
            ServiceStatus.Text(Text(L"Refresh to verify the service registration.",L"请刷新以重新验证服务登记。"));
            Result.Text(error);}Buttons();}
    }
    void Confirmation(Button const& button,std::string action,wchar_t const* en,wchar_t const* zh,wchar_t const* acceptEn,wchar_t const* acceptZh)
    {
        namespace C=winrt::Windows::UI::Xaml::Controls;
        C::Flyout flyout;Panel panel;panel.Spacing(14);auto note=Label(en,zh);note.MaxWidth(420);panel.Children().Append(note);
        Button accept;accept.Content(winrt::box_value(Text(acceptEn,acceptZh)));accept.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Right);panel.Children().Append(accept);flyout.Content(panel);button.Flyout(flyout);
        std::weak_ptr<NativeRuntimeLifecycleView> weak=shared_from_this();
        auto review=std::make_shared<std::uint64_t>(0);
        if(action=="Upgrade") flyout.Opening([weak,note,accept,review,en,zh](auto const&,auto const&)
        {
            if(auto self=weak.lock())
            {
                *review=self->ServiceReview;
                accept.IsEnabled(self->ServiceActions.Upgrade);
                note.Text(winrt::hstring(std::wstring(self->ServiceStatus.Text().c_str())+L"\n\n"+self->Text(en,zh)));
            }
        });
        accept.Click([weak,flyout,action,review](auto const&,auto const&)
        {
            flyout.Hide();
            if(auto self=weak.lock())
            {
                if(action=="Upgrade"&&*review!=self->ServiceReview)
                {
                    self->Result.Text(self->Text(L"The reviewed service changed. Open a fresh confirmation.",
                        L"已核对的运行服务发生变化，请重新打开确认。"));
                    return;
                }
                self->Run(action);
            }
        });
    }
    void Build()
    {
        namespace C=winrt::Windows::UI::Xaml::Controls;Root.Spacing(20);
        Panel registration;registration.Spacing(8);registration.Children().Append(Label(L"Host runtime service",L"宿主机运行服务",true));
        Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);registration.Children().Append(Status);
        ServiceStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);ServiceStatus.IsTextSelectionEnabled(true);
        Identify(ServiceStatus,L"NativeRuntimeServicePreflight");registration.Children().Append(ServiceStatus);
        registration.Children().Append(Label(L"Updating the desktop package does not restart this service or its workers. A service upgrade stops VMs according to their configured policies.",L"更新桌面应用不会重启本服务或虚拟机工作进程。升级服务会按已设置的策略关闭虚拟机。"));
        ServiceError.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Identify(ServiceError,L"NativeRuntimeLastServiceError");ServiceError.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);registration.Children().Append(ServiceError);
        registration.Children().Append(Label(L"Policies use the saved VM configuration and work independently of connection windows. Save device settings before registering. Installation and upgrades require administrator privileges.",L"策略使用已保存的虚拟机配置，不依赖连接窗口。请先保存设备设置再注册。安装与升级需要管理员权限。"));
        Caption(Service,L'\xE713',Text(L"Install a stopped service",L"安装已停止的服务"));Identify(Service,L"NativeRuntimeInstall");registration.Children().Append(Service);
        Caption(Upgrade,L'\xE898',Text(L"Upgrade runtime service…",L"升级运行服务…"));Identify(Upgrade,L"NativeRuntimeUpgrade");registration.Children().Append(Upgrade);
        Confirmation(Upgrade,"Upgrade",L"Upgrade applies every registered VM's configured stop policy, then restarts the service and applies startup policies. Continue?",L"升级会先对已注册虚拟机执行其关闭策略，然后重启服务并应用启动策略。是否继续？",L"Upgrade service",L"升级服务");Root.Children().Append(registration);
        Panel memoryPanel;memoryPanel.Spacing(8);memoryPanel.Children().Append(Label(L"Dynamic memory status",L"动态内存状态",true));
        MemoryStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);MemoryStatus.IsTextSelectionEnabled(true);Identify(MemoryStatus,L"NativeRuntimeDynamicMemoryStatus");
        MemoryStatus.Text(Text(L"Refresh status to read the running VM's memory controller.",L"刷新状态以读取运行中虚拟机的内存调节状态。"));memoryPanel.Children().Append(MemoryStatus);Root.Children().Append(memoryPanel);
        Panel startup;startup.Spacing(8);startup.Children().Append(Label(L"When the host starts",L"宿主机启动时",true));
        Choice(Start,L"Nothing",Text(L"Do not start automatically",L"不自动启动"));Choice(Start,L"StartIfRunning",Text(L"Start if previously running",L"恢复此前运行的虚拟机"));Choice(Start,L"Start",Text(L"Always start",L"始终自动启动"));Start.SelectedIndex(0);Start.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);Identify(Start,L"NativeRuntimeStartPolicy");startup.Children().Append(Start);
        Delay.Header(winrt::box_value(Text(L"Startup delay (seconds, 0–86400)",L"启动延迟（秒，0–86400）")));Delay.Text(L"0");Identify(Delay,L"NativeRuntimeStartDelay");startup.Children().Append(Delay);Root.Children().Append(startup);
        Panel shutdown;shutdown.Spacing(8);shutdown.Children().Append(Label(L"When the host shuts down",L"宿主机关机时",true));
        Choice(Stop,L"Shutdown",Text(L"Shut down the guest normally",L"正常关闭客体系统"));Choice(Stop,L"Save",Text(L"Save execution state",L"保存执行状态"));Choice(Stop,L"TurnOff",Text(L"Force power off",L"强制关闭电源"));Stop.SelectedIndex(0);Stop.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);Identify(Stop,L"NativeRuntimeStopPolicy");shutdown.Children().Append(Stop);
        shutdown.Children().Append(Label(L"Normal shutdown needs guest support. Saved state may be unavailable with GPU-PV or passthrough devices.",L"正常关机需要客体支持。GPU-PV 或直通设备可能无法保存执行状态。"));
        Timeout.Header(winrt::box_value(Text(L"Shutdown timeout (seconds, 1–600)",L"关闭超时（秒，1–600）")));Timeout.Text(L"120");Identify(Timeout,L"NativeRuntimeStopTimeout");shutdown.Children().Append(Timeout);
        Force.Content(winrt::box_value(Text(L"Allow forced power-off after timeout",L"超时后允许强制断电")));Force.IsChecked(false);Identify(Force,L"NativeRuntimeForceOnTimeout");shutdown.Children().Append(Force);Root.Children().Append(shutdown);
        Panel actions;actions.Orientation(C::Orientation::Horizontal);actions.Spacing(8);Identify(Save,L"NativeRuntimeSavePolicy");Caption(Refresh,L'\xE72C',Text(L"Refresh status",L"刷新状态"));Identify(Refresh,L"NativeRuntimeRefresh");actions.Children().Append(Save);actions.Children().Append(Refresh);Root.Children().Append(actions);
        Panel removal;removal.Spacing(8);removal.Children().Append(Label(L"Remove host registration",L"移除宿主机登记",true));removal.Children().Append(Label(L"Stop the VM first. Removing its registration keeps its configuration and disks, and withdraws its service-approved guest-file access.",L"请先停止虚拟机。移除登记会保留配置与磁盘，并撤销此服务登记批准的客体文件访问。"));
        Caption(Remove,L'\xE74D',Text(L"Remove registration…",L"移除登记…"));Identify(Remove,L"NativeRuntimeUnregister");removal.Children().Append(Remove);Confirmation(Remove,"Unregister",L"Remove this stopped VM from the host runtime service? Its files and disks will be kept.",L"从宿主机运行服务移除此已停止的虚拟机登记？配置与磁盘将保留。",L"Remove registration",L"移除登记");Root.Children().Append(removal);
        Result.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Identify(Result,L"NativeRuntimeResult");Root.Children().Append(Result);
        std::weak_ptr<NativeRuntimeLifecycleView> weak=shared_from_this();
        Save.Click([weak](auto const&,auto const&){if(auto self=weak.lock())self->Run("Save");});Refresh.Click([weak](auto const&,auto const&){if(auto self=weak.lock())self->Run("Refresh");});Service.Click([weak](auto const&,auto const&){if(auto self=weak.lock())self->Run("Install");});
        try{Save.Style(winrt::Windows::UI::Xaml::Application::Current().Resources().Lookup(winrt::box_value(L"AccentButtonStyle")).as<winrt::Windows::UI::Xaml::Style>());}catch(...){}
        Root.Unloaded([weak](auto const&,auto const&){if(auto self=weak.lock())self->Closed=true;});Buttons();
    }
public:
    Panel Root;
    bool CanClone()const{return !Busy&&!Closed&&!Unknown&&!RemovalPending&&!Id.empty()&&State=="Stopped";}
    std::function<Json(Json const&)> VirtualPciOperation()
    {
        if(!CanDiagnose())throw winrt::hresult_illegal_method_call(L"Refresh the selected managed runtime before live PCI work.");
        auto scope=Scope;auto id=Id;auto execute=Execute;
        return [scope,id,execute](Json const& inner)
        {
            auto statusRequest=scope;statusRequest["Action"]="GuestRuntimeStatus";statusRequest["Id"]=id;
            auto status=execute(statusRequest);auto request=scope;
            request["Action"]="VirtualPci";request["Id"]=id;request["ExpectedInstance"]=status.at("Instance");request["Request"]=inner;
            return execute(request);
        };
    }
    bool CanDiagnose()const{return !Busy&&!Closed&&!Unknown&&!RemovalPending&&!Id.empty();}
    winrt::Windows::Foundation::IAsyncAction ShowDiagnostics(winrt::Windows::UI::Xaml::FrameworkElement anchor,bool wer)
    {
        if(!CanDiagnose())throw winrt::hresult_illegal_method_call(L"Refresh the selected VM's runtime registration before opening diagnostics.");
        auto lifetime=shared_from_this();
        auto binding=std::make_shared<HcsRuntimeDiagnosticsBinding>(Scope,Id,Execute);
        Busy=true;Buttons();winrt::hstring error;
        try
        {
            if(wer)co_await ShowHcsWerReportDiagnostics(anchor,HcsRuntimeDiagnosticsBinding::WerOperations(binding));
            else co_await ShowGuestCrashDiagnostics(anchor,HcsRuntimeDiagnosticsBinding::GuestCrashOperations(binding));
        }
        catch(winrt::hresult_error const& failure){error=failure.message();}
        catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        if(!Closed){Busy=false;Buttons();if(!error.empty())Result.Text(error);else Run("Refresh");}
    }
    winrt::Windows::Foundation::IAsyncAction ShowClone(winrt::Windows::UI::Xaml::FrameworkElement anchor)
    {
        if(!CanClone())throw winrt::hresult_illegal_method_call(CloneViewText(L"CloneStoppedRequired",L"Refresh the runtime status and stop the registered source before cloning.",L"请刷新运行状态，并先关闭已注册的源虚拟机。"));
        auto lifetime=shared_from_this();auto scope=Scope;auto id=Id;auto execute=Execute;
        HcsCloneViewOperations operations;operations.SourceId=id;operations.SourceName=Name.empty()?winrt::to_string(std::filesystem::path(Configuration).stem().wstring()):Name;operations.SourceConfigurationPath=Source;
        operations.Execute=[scope,id,execute](Json request)
        {for(auto const& [key,value]:scope.items())request[key]=value;request["Id"]=id;return execute(request);};
        Busy=true;Buttons();winrt::hstring error;
        try{co_await ShowHcsCloneManager(anchor,std::move(operations));}
        catch(winrt::hresult_error const& failure){error=failure.message();}
        catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        if(!Closed){Busy=false;Buttons();if(!error.empty())Result.Text(error);else Run("Refresh");}
    }
    static std::shared_ptr<NativeRuntimeLifecycleView> Create(std::wstring const& configuration,std::function<Json(Json const&)> execute)
    {
        auto view=std::make_shared<NativeRuntimeLifecycleView>();view->Configuration=::GetAbsolutePath(configuration);view->Source=winrt::to_string(view->Configuration);view->Execute=std::move(execute);view->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;view->Build();view->Run("Refresh");return view;
    }
};
}
