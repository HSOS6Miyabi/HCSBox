// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.Resources.Core.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NanaBox
{
    // Execute must retain the selected authenticated registration (Id, Root and
    // ServiceName). It must not capture a page or connection-window pointer.
    struct HcsCloneViewOperations
    {
        std::string SourceId,SourceName,SourceConfigurationPath;
        std::function<nlohmann::json(nlohmann::json const&)> Execute;
    };
    inline winrt::hstring CloneViewText(wchar_t const* key,wchar_t const* english,wchar_t const* chinese)
    {
        try
        {
            auto value=winrt::Windows::ApplicationModel::Resources::Core::ResourceManager::Current()
                .MainResourceMap().GetSubtree(L"VirtualMachineSettingsPage").GetValue(key).ValueAsString();
            if(!value.empty())return value;
        }
        catch(...){}
        return PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE?chinese:english;
    }
    inline winrt::Windows::Foundation::IAsyncAction ShowHcsCloneManager(
        winrt::Windows::UI::Xaml::FrameworkElement anchor,HcsCloneViewOperations operations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||operations.SourceId.empty()||!operations.Execute)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;
            Controls::TextBox Target;
            Controls::TextBlock Source,Note,PlanText,Status;
            Controls::CheckBox Confirm;
            Controls::ProgressBar Progress;
            HcsCloneViewOperations Operations;
            Json Plan=nullptr;
            bool Busy=false,Closed=false,Attempted=false,Registered=false;
            void Form()
            {
                Target.IsEnabled(!Busy&&Plan.is_null());Confirm.IsEnabled(!Busy&&!Registered&&!Plan.is_null());
                Dialog.PrimaryButtonText(Plan.is_null()?CloneViewText(L"CloneReview",L"Review clone plan",L"查看克隆计划"):
                    Attempted?CloneViewText(L"CloneContinue",L"Continue this clone",L"继续此克隆"):
                    CloneViewText(L"CloneCreate",L"Create stopped clone",L"创建关闭状态的克隆"));
                Dialog.IsPrimaryButtonEnabled(!Busy&&!Registered&&!Target.Text().empty()&&
                    (Plan.is_null()||(Confirm.IsChecked()&&Confirm.IsChecked().Value())));
                Dialog.SecondaryButtonText(!Plan.is_null()&&!Attempted?CloneViewText(L"CloneRevise",L"Change target",L"修改目标"):L"");
                Dialog.IsSecondaryButtonEnabled(!Busy&&!Attempted&&!Plan.is_null());
                Confirm.Visibility(Plan.is_null()?Xaml::Visibility::Collapsed:Xaml::Visibility::Visible);
                Progress.Visibility(Busy?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);
            }
            static std::wstring Value(Json const& value,char const* key)
            {auto item=value.find(key);return item!=value.end()&&item->is_string()?std::wstring(winrt::to_hstring(item->get<std::string>()).c_str()):std::wstring();}
            void Describe(Json const& value)
            {
                std::wstring text=CloneViewText(L"CloneTarget",L"Target",L"目标").c_str();
                text+=L": "+Value(Plan,"TargetName");
                for(auto key:{"TargetConfigurationPath","TargetDiskRoot"})
                {auto path=Value(value,key);if(path.empty())path=Value(Plan,key);if(!path.empty())text+=L"\n"+path;}
                text+=L"\n\n"+std::wstring(CloneViewText(L"CloneDisks",L"Independent disk copies",L"独立磁盘副本").c_str());
                if(Plan.contains("Disks")&&Plan.at("Disks").is_array())for(auto const& disk:Plan.at("Disks"))
                {
                    text+=L"\n"+Value(disk,"Source");auto target=Value(disk,"Target");if(!target.empty())text+=L"\n  → "+target;
                    auto kind=Value(disk,"Kind");if(!kind.empty())text+=L" ("+kind+L")";
                }
                text+=L"\n\n"+std::wstring(CloneViewText(L"CloneSpaceNote",L"Disk space is checked during copying. If space is insufficient, this operation waits; free space and continue the same clone.",L"复制期间检查磁盘空间。空间不足时此操作等待；释放空间后继续同一克隆。").c_str());
                if(Plan.contains("Warnings")&&Plan.at("Warnings").is_array())for(auto const& warning:Plan.at("Warnings"))
                    if(warning.is_string())text+=L"\n• "+std::wstring(winrt::to_hstring(warning.get<std::string>()).c_str());
                auto id=Value(value,"OperationId");if(id.empty())id=Value(Plan,"OperationId");
                if(!id.empty())text+=L"\n\n"+std::wstring(CloneViewText(L"CloneOperation",L"Operation",L"操作编号").c_str())+L": "+id;
                PlanText.Text(text);
            }
        };
        auto state=std::make_shared<State>();state->Operations=std::move(operations);auto weak=std::weak_ptr<State>(state);
        state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(CloneViewText(L"CloneTitle",L"Clone native virtual machine",L"克隆原生虚拟机")));
        state->Dialog.CloseButtonText(CloneViewText(L"CloneClose",L"Close",L"关闭"));state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
        state->Source.Text(CloneViewText(L"CloneSource",L"Source",L"源")+L": "+winrt::to_hstring(state->Operations.SourceName)+L"\n"+
            winrt::to_hstring(state->Operations.SourceId)+L"\n"+winrt::to_hstring(state->Operations.SourceConfigurationPath));
        state->Target.Header(winrt::box_value(CloneViewText(L"CloneName",L"New virtual machine name",L"新虚拟机名称")));state->Target.MaxLength(128);
        state->Target.Text(winrt::to_hstring(state->Operations.SourceName)+L" clone");
        state->Note.Text(CloneViewText(L"CloneNote",L"The source must already be stopped. Running or paused sources are rejected. The clone receives independent disks and a new identity, and remains stopped. RAM and execution state are excluded. Guest OS names, credentials and network addresses may still need changes before first start.",L"源虚拟机必须已关闭，运行中或暂停的源会被拒绝。克隆使用独立磁盘和新身份，完成后保持关闭，不复制内存与执行状态。首次启动前可能仍需更改客体系统名称、凭据与网络地址。"));
        Controls::TextBlock confirmation;confirmation.Text(CloneViewText(L"CloneConfirm",L"I reviewed the source, target and disk copy plan. Create this independent clone and leave it stopped.",L"我已核对源、目标和磁盘复制计划，确认创建此独立克隆并保持关闭。"));confirmation.TextWrapping(Xaml::TextWrapping::Wrap);state->Confirm.Content(confirmation);state->Confirm.IsChecked(false);
        Controls::StackPanel content;content.Spacing(12);content.MinWidth(360);content.MaxWidth(640);
        for(auto const& block:{state->Source,state->Note,state->PlanText,state->Status}){block.TextWrapping(Xaml::TextWrapping::Wrap);block.IsTextSelectionEnabled(true);}
        state->Progress.IsIndeterminate(true);
        for(auto const& element:std::vector<Xaml::UIElement>{state->Source,state->Note,state->Target,state->PlanText,state->Confirm,state->Progress,state->Status})content.Children().Append(element);
        Controls::ScrollViewer scroll;scroll.MaxHeight(620);scroll.HorizontalScrollBarVisibility(Controls::ScrollBarVisibility::Disabled);scroll.Content(content);state->Dialog.Content(scroll);
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,L"CloneManager");
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Target,L"CloneTargetName");
        Xaml::Automation::AutomationProperties::SetAutomationId(state->PlanText,L"ClonePlan");
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Status,L"CloneStatus");
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Confirm,L"CloneConfirmation");
        state->Target.TextChanged([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->Confirm.Checked([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->Confirm.Unchecked([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->Dialog.SecondaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)
        {
            args.Cancel(true);if(auto value=weak.lock())if(!value->Busy&&!value->Attempted)
            {value->Plan=nullptr;value->Confirm.IsChecked(false);value->PlanText.Text(L"");value->Status.Text(L"");value->Form();}
        });
        state->Dialog.Closing([weak](auto const&,Controls::ContentDialogClosingEventArgs const& args){if(auto value=weak.lock())if(value->Busy&&!value->Closed)args.Cancel(true);});
        state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {
            args.Cancel(true);auto state=weak.lock();if(!state||state->Busy||state->Closed||state->Registered)co_return;
            bool planning=state->Plan.is_null();if(!planning&&(!state->Confirm.IsChecked()||!state->Confirm.IsChecked().Value()))co_return;
            auto deferral=args.GetDeferral();auto ui=winrt::apartment_context();winrt::hstring error;
            state->Busy=true;state->Form();state->Status.Text(planning?
                CloneViewText(L"ClonePlanning",L"Checking the stopped source and preparing the target plan…",L"正在检查已关闭的源并准备目标计划…"):
                CloneViewText(L"CloneCopying",L"Copying independent disks and registering the stopped target. This may take time…",L"正在复制独立磁盘并注册关闭状态的目标，可能需要较长时间…"));
            try
            {
                Json request={{"Action",planning?"CloneStoppedPlan":"CloneStopped"},{"TargetName",winrt::to_string(state->Target.Text())}};
                if(!planning)
                {
                    request["ExpectedRevision"]=state->Plan.at("ExpectedRevision");request["OperationId"]=state->Plan.at("OperationId");request["Confirmed"]=true;state->Attempted=true;
                }
                co_await winrt::resume_background();auto result=state->Operations.Execute(request);co_await ui;
                if(!state->Closed)
                {
                    if(!result.value("Success",false))
                    {
                        auto message=State::Value(result,"Message");if(message.empty())message=State::Value(result,"Error");
                        if(message.empty())message=CloneViewText(L"CloneFailed",L"The clone operation failed. Its operation identity is retained for recovery.",L"克隆操作失败，操作编号已保留以便恢复。").c_str();
                        throw winrt::hresult_error(E_FAIL,winrt::hstring(message));
                    }
                    if(planning)
                    {
                        if(!result.contains("ExpectedRevision")||!result.contains("OperationId")||!result.at("OperationId").is_string())throw winrt::hresult_invalid_argument(L"The clone plan has no protected operation identity.");
                        state->Plan=std::move(result);state->Describe(state->Plan);
                        state->Status.Text(CloneViewText(L"CloneReviewNote",L"Review this plan, then confirm below. The target name is reserved for this operation.",L"请核对计划，然后勾选下方确认。目标名称已绑定此操作。"));
                    }
                    else
                    {
                        state->Describe(result);auto phase=result.value("State",std::string());state->Registered=phase=="Registered";
                        state->Status.Text(state->Registered?CloneViewText(L"CloneReady",L"Clone created and registered. It is stopped; start it explicitly when ready.",L"克隆已创建并注册，当前保持关闭。准备就绪后请主动启动。"):
                            phase=="WaitingForSpace"?CloneViewText(L"CloneWaiting",L"Waiting for free disk space. Files and the operation are retained. Free space, then continue this clone.",L"正在等待可用磁盘空间，文件及操作均已保留。请释放空间，然后继续此克隆。"):
                            CloneViewText(L"ClonePending",L"The operation is retained. Continue this same clone to inspect or resume it.",L"操作已保留。请继续同一克隆以检查或恢复。"));
                    }
                }
            }
            catch(winrt::hresult_error const& failure){error=failure.message();}
            catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}
            catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
            co_await ui;state->Busy=false;
            if(!state->Closed){if(!error.empty())state->Status.Text(error);state->Form();}deferral.Complete();
        });
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto value=weak.lock()){value->Closed=true;value->Dialog.Hide();}});
        state->Form();co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
