// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCredentialGuardService.h"
#include "HcsHostedContainerStart.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox
{
inline wchar_t const* HcsContainerCredentialGuardViewText(wchar_t const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
}
inline std::string HcsContainerCredentialGuardViewText(char const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? winrt::to_string(chinese) : std::string(english);
}

inline std::string HcsContainerCredentialGuardViewLabel(std::string const& value)
{
    if(value == "Registered") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Registered", L"已注册"));
    if(value == "Creating") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Creating", L"正在创建"));
    if(value == "Created") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Created", L"已创建"));
    if(value == "Starting") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Starting", L"正在启动"));
    if(value == "Running") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Running", L"正在运行"));
    if(value == "Stopping") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Stopping", L"正在停止"));
    if(value == "Stopped") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Stopped", L"已停止"));
    if(value == "Terminated") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Terminated", L"已终止"));
    if(value == "Failed") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Failed", L"失败"));
    if(value == "Unknown") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Unknown", L"未知"));
    if(value == "Ready") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Ready", L"就绪"));
    if(value == "Deleted") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Deleted", L"已删除"));
    if(value == "ReadOnly") return winrt::to_string(HcsContainerCredentialGuardViewText(L"ReadOnly", L"只读"));
    if(value == "Writable") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Writable", L"可写"));
    if(value == "Scratch") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Scratch", L"临时磁盘"));
    if(value == "Active") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Active", L"活动"));
    if(value == "Exited") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Exited", L"已退出"));
    if(value == "Pending") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Pending", L"等待中"));
    if(value == "Retained") return winrt::to_string(HcsContainerCredentialGuardViewText(L"Retained", L"已保留"));
    return value;
}

inline winrt::Windows::Foundation::IAsyncAction ShowContainerCredentialGuardManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    using namespace ContainerCCG;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;
        C::ComboBox Actions,Credentials,Containers,Consumers;
        C::TextBox Id;C::PasswordBox Spec;C::TextBlock Status;C::Button Run;
        Snapshot Data;bool Busy=false,Closed=false,Ready=false;
        void EnableInputs(bool enabled)
        {
            for(auto const& child:Panel.Children())
                if(auto control=child.try_as<C::Control>())control.IsEnabled(enabled);
        }
        void Render()
        {
            Credentials.Items().Clear();Containers.Items().Clear();Consumers.Items().Clear();
            for(auto const& r:Data.Credentials.Rows)
            {
                C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.Id+" | "+Wire(r.Link)+" | "+
                    (r.SecretRetirementPending?HcsContainerCredentialGuardViewText("Secret cleanup pending", L"等待清理机密"):r.State==Phase::Active?HcsContainerCredentialGuardViewText("Active", L"活动"):HcsContainerCredentialGuardViewText("Needs reconciliation", L"需要协调")))));Credentials.Items().Append(item);
            }
            for(auto const& r:Data.Containers)
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.Selection.Id+" | "+HcsContainerCredentialGuardViewLabel(r.Phase))));Containers.Items().Append(item);}
            for(auto const& r:Data.Consumers)
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.ContainerId+" | "+r.CcgId+" | "+HcsContainerCredentialGuardViewLabel(r.Phase))));Consumers.Items().Append(item);}
            if(!Data.Credentials.Rows.empty())Credentials.SelectedIndex(0);
            if(!Data.Containers.empty())Containers.SelectedIndex(0);
            if(!Data.Consumers.empty())Consumers.SelectedIndex(0);
            Ready=Data.Credentials.NativeInventoryVerified&&Data.Credentials.Capability==Support::Available;
            if(Ready)Status.Text(HcsContainerCredentialGuardViewText(L"Inventory verified. Credential values are hidden. Process-isolated containers use Local RPC.", L"清单已验证。凭据值已隐藏。进程隔离容器使用本地 RPC。"));
            else switch(Data.Credentials.Capability)
            {
                case Support::MissingApi:Status.Text(HcsContainerCredentialGuardViewText(L"Required HCS APIs are missing on this host. Native instance presence is unknown.", L"此主机缺少所需的 HCS API。无法确定原生实例是否存在。"));break;
                case Support::UnsupportedProperty:Status.Text(HcsContainerCredentialGuardViewText(L"This host does not support the HCS Container Credential Guard property. Native instance presence is unknown.", L"此主机不支持 HCS Container Credential Guard 属性。无法确定原生实例是否存在。"));break;
                case Support::AccessDenied:Status.Text(HcsContainerCredentialGuardViewText(L"Access to Container Credential Guard was denied. Native instance presence is unknown.", L"访问 Container Credential Guard 被拒绝。无法确定原生实例是否存在。"));break;
                default:Status.Text(HcsContainerCredentialGuardViewText(L"Container Credential Guard support is unverified. Native instance presence is unknown.", L"尚未验证 Container Credential Guard 支持。无法确定原生实例是否存在。"));break;
            }
        }
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);
    C::TextBlock explanation;explanation.Text(HcsContainerCredentialGuardViewText(L"Provides domain credentials to Windows containers through the Host Compute Service. This does not configure guest Windows Credential Guard or VBS.", L"通过主机计算服务向 Windows 容器提供域凭据。此功能不配置来宾 Windows Credential Guard 或 VBS。"));
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(explanation);
    for(auto label:{HcsContainerCredentialGuardViewText(L"Refresh inventory", L"刷新清单"),HcsContainerCredentialGuardViewText(L"Add Local RPC credential", L"添加本地 RPC 凭据"),HcsContainerCredentialGuardViewText(L"Remove selected credential", L"移除所选凭据"),HcsContainerCredentialGuardViewText(L"Create selected container with credential", L"使用凭据创建所选容器"),HcsContainerCredentialGuardViewText(L"Release exited consumer", L"释放已退出的使用者"),
        HcsContainerCredentialGuardViewText(L"Start selected container", L"启动所选容器"),HcsContainerCredentialGuardViewText(L"Stop selected container", L"停止所选容器"),HcsContainerCredentialGuardViewText(L"Terminate selected container", L"终止所选容器"),HcsContainerCredentialGuardViewText(L"Delete selected container registration", L"删除所选容器注册信息"),HcsContainerCredentialGuardViewText(L"Reconcile observed consumer", L"协调已观察到的使用者"),
        HcsContainerCredentialGuardViewText(L"Inspect credential operation", L"检查凭据操作"),HcsContainerCredentialGuardViewText(L"Reconcile credential operation", L"协调凭据操作")})
    {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::hstring(label)));state->Actions.Items().Append(item);}
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Id.Header(winrt::box_value(HcsContainerCredentialGuardViewText(L"New instance ID", L"新实例 ID")));state->Panel.Children().Append(state->Id);
    state->Spec.Header(winrt::box_value(HcsContainerCredentialGuardViewText(L"Credential specification JSON (private)", L"凭据规范 JSON（私密）")));state->Panel.Children().Append(state->Spec);
    state->Credentials.Header(winrt::box_value(HcsContainerCredentialGuardViewText(L"Owned credentials", L"受管凭据")));state->Panel.Children().Append(state->Credentials);
    state->Containers.Header(winrt::box_value(HcsContainerCredentialGuardViewText(L"Owned container", L"受管容器")));state->Panel.Children().Append(state->Containers);
    state->Consumers.Header(winrt::box_value(HcsContainerCredentialGuardViewText(L"Retained consumers", L"保留的使用者")));state->Panel.Children().Append(state->Consumers);
    state->Run.Content(winrt::box_value(HcsContainerCredentialGuardViewText(L"Apply selected action", L"应用所选操作")));state->Panel.Children().Append(state->Run);
    state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    state->Dialog.Title(winrt::box_value(HcsContainerCredentialGuardViewText(L"Container Credential Guard", L"容器凭据保护（Container Credential Guard）")));state->Dialog.Content(state->Panel);
    state->Dialog.CloseButtonText(HcsContainerCredentialGuardViewText(L"Close", L"关闭"));state->Dialog.XamlRoot(anchor.XamlRoot());
    std::weak_ptr<State> weak=state;
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto state=weak.lock();if(!state)co_return;
        if(state->Busy||state->Closed)co_return;
        auto action=state->Actions.SelectedIndex();auto ccg=state->Credentials.SelectedIndex();
        auto container=state->Containers.SelectedIndex(),consumer=state->Consumers.SelectedIndex();
        auto id=winrt::to_string(state->Id.Text());
        Secret spec(winrt::to_string(state->Spec.Password()));state->Spec.Password(L"");
        auto data=state->Data;
        if(action!=0&&action<10&&!state->Ready){state->Status.Text(HcsContainerCredentialGuardViewText(L"Refresh and verify native support before applying an action.", L"应用操作前请刷新并验证原生支持。"));co_return;}
        state->Busy=true;state->EnableInputs(false);winrt::apartment_context ui;
        // Capture exact identity/epoch/revision from Data before confirmation.
        // The existing modern flyout defaults to Cancel and suppresses Enter.
        if(action==2||action==7||action==8)
        {
            std::string target;winrt::hstring label;
            if(action==2&&ccg>=0&&static_cast<std::size_t>(ccg)<data.Credentials.Rows.size())
            {
                auto const& row=data.Credentials.Rows.at(ccg);label=HcsContainerCredentialGuardViewText(L"Remove credential instance", L"移除凭据实例");
                target=row.Id+HcsContainerCredentialGuardViewText("\nEpoch: ", L"\n纪元：")+row.Epoch+HcsContainerCredentialGuardViewText("\nCatalog revision: ", L"\n目录修订版本：")+std::to_string(data.Credentials.Revision);
            }
            else if(action!=2&&container>=0&&static_cast<std::size_t>(container)<data.Containers.size())
            {
                auto const& selection=data.Containers.at(container).Selection;label=action==7?HcsContainerCredentialGuardViewText(L"Terminate container", L"终止容器"):HcsContainerCredentialGuardViewText(L"Delete container registration", L"删除容器注册信息");
                target=selection.Id+HcsContainerCredentialGuardViewText("\nEpoch: ", L"\n纪元：")+selection.Epoch+HcsContainerCredentialGuardViewText("\nCatalog revision: ", L"\n目录修订版本：")+std::to_string(selection.Revision);
            }
            bool approved=false;
            if(!target.empty())try{approved=co_await ::NanaBox::ConfirmCheckpointAction(state->Run,winrt::to_hstring(target),label,true);}catch(...){}
            if(!approved||state->Closed)
            {
                state->Busy=false;if(!state->Closed){state->EnableInputs(true);state->Status.Text(HcsContainerCredentialGuardViewText(L"Action cancelled. No request was submitted.", L"操作已取消，未提交请求。"));}co_return;
            }
        }
        bool success=false;std::string notice;
        co_await winrt::resume_background();
        try
        {
            if(action==1)
            {if(!state->Ready)throw std::runtime_error("Refresh first");AddInput add{id,Transport::Lrpc,std::move(spec)};
                auto result=ExecuteOwned({Action::Add,data.Credentials.Revision,id,{}},&add);
                auto row=std::find_if(result.Rows.begin(),result.Rows.end(),[&](auto const& r){return r.Id==id&&r.State==Phase::Active;});
                if(row==result.Rows.end())throw std::runtime_error("Credential add unverified");}
            else if(action==2)
            {if(ccg<0)throw std::runtime_error("Select credential");auto const& row=data.Credentials.Rows.at(ccg);auto result=ExecuteOwned(RemoveSelection(data.Credentials,row));
                auto retained=std::find_if(result.Rows.begin(),result.Rows.end(),[&](auto const& r){return r.Id==row.Id;});
                if(retained!=result.Rows.end()&&!retained->SecretRetirementPending)throw std::runtime_error("Credential removal unverified");
                notice=result.Notice;}
            else if(action==3)
            {if(ccg<0||container<0)throw std::runtime_error("Select resources");auto const& row=data.Credentials.Rows.at(ccg);
                auto result=CreateOwnedContainer(data.Containers.at(container).Selection,data.Credentials.Revision,row.Id,row.Epoch);
                if(!result.value("Success",false))throw std::runtime_error("Container creation unverified");}
            else if(action==4)
            {if(consumer<0||container<0)throw std::runtime_error("Select resources");ReleaseExitedConsumer(data.Consumers.at(consumer).Lease,data.Containers.at(container).Selection);}
            else if(action>=5&&action<=8)
            {
                if(container<0)throw std::runtime_error("Select container");
                auto operation=action==5?OwnedContainerAction::Start:action==6?OwnedContainerAction::Stop:action==7?OwnedContainerAction::Terminate:OwnedContainerAction::Delete;
                auto const& selected=data.Containers.at(container);
                if(action==5&&selected.Hosted)
                {
                    auto result=::NanaBox::HostedSystems::StartHostedContainer(selected.Selection.Id,selected.Selection.Epoch,selected.Selection.Revision);
                    if(!result.value("Success",false))throw std::runtime_error("Hosted container start is not verified");
                }
                else ControlOwnedContainer(selected.Selection,operation);
            }
            else if(action==9)
            {if(consumer<0||container<0)throw std::runtime_error("Select resources");ReconcileObservedConsumer(data.Consumers.at(consumer).Lease,data.Containers.at(container).Selection);}
            else if(action==10||action==11)
            {
                if(ccg<0)throw std::runtime_error("Select credential");auto const& row=data.Credentials.Rows.at(ccg);
                auto result=ExecuteOwned({action==10?Action::Inspect:Action::Reconcile,data.Credentials.Revision,row.Id,row.Epoch});
                notice=result.Notice;
            }
            else if(action!=0)throw std::runtime_error("Invalid action");
            auto updated=ReadOwnedSnapshot();
            co_await ui;if(!state->Closed){state->Data=std::move(updated);state->Render();if(!notice.empty())state->Status.Text(winrt::to_hstring(notice));}success=true;
        }
        catch(...){ /* errors deliberately have no native/secret payload */ }
        co_await ui;
        if(!state->Closed)
        {
            if(!success){state->Ready=false;state->Status.Text(HcsContainerCredentialGuardViewText(L"The action could not be verified. Refresh inventory and inspect retained ownership before retrying.", L"无法验证操作。请刷新清单并检查保留的所有权，然后重试。"));}
            state->EnableInputs(true);
        }
        state->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& args){if(auto state=weak.lock())if(state->Busy)args.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto state=weak.lock()){state->Closed=true;state->Spec.Password(L"");}});
    apply();co_await state->Dialog.ShowAsync();
}
}
