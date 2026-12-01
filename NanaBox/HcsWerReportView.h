// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsWerReport.h"
#include <functional>
#include <memory>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
struct HcsWerReportViewOperations
{
    std::function<nlohmann::json()> Plan;
    std::function<nlohmann::json(nlohmann::json const&)> Submit;
};
inline winrt::Windows::Foundation::IAsyncAction ShowHcsWerReportDiagnostics(
    winrt::Windows::UI::Xaml::FrameworkElement anchor,HcsWerReportViewOperations operations)
{
    namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
    if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!operations.Plan||!operations.Submit)co_return;
    struct State
    {
        Controls::ContentDialog Dialog;Controls::TextBlock Review,Result;Controls::Button Refresh;Controls::CheckBox Confirm;
        HcsWerReportViewOperations Operations;Json Plan;bool Busy=false,Closed=false,Chinese=false;
        std::wstring Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
        void Buttons()
        {
            auto checked=Confirm.IsChecked();Refresh.IsEnabled(!Busy);Confirm.IsEnabled(!Busy&&Plan.value("CanSubmit",false));
            Dialog.IsPrimaryButtonEnabled(!Busy&&Plan.value("CanSubmit",false)&&checked&&checked.Value());
            Dialog.IsSecondaryButtonEnabled(!Busy&&Plan.value("ReportAvailable",false)&&!Plan.value("Attempted",false));
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool submit,bool dismiss=false)
        {
            if(Busy||Closed)co_return;auto checked=Confirm.IsChecked();
            if(submit&&!dismiss&&(!Plan.value("CanSubmit",false)||!checked||!checked.Value()))co_return;
            if(dismiss&&(!Plan.value("ReportAvailable",false)||Plan.value("Attempted",false)))co_return;
            Busy=true;auto reviewed=Plan;Plan=Json::object();Confirm.IsChecked(false);Buttons();winrt::apartment_context ui;winrt::hstring failure;
            try
            {
                co_await winrt::resume_background();Json result;
                if(submit)
                {
                    GUID id{};winrt::check_hresult(::CoCreateGuid(&id));
                    result=Operations.Submit({{"Version",1},{"Action",dismiss?"HcsDismissWerReport":"HcsSubmitWerReport"},{"RuntimeId",reviewed.at("RuntimeId")},
                        {"ExpectedRevision",reviewed.at("Revision")},{"ReportId",reviewed.at("ReportId")},
                        {"RequestId",CanonicalNativeCheckpointId(winrt::to_string(winrt::to_hstring(winrt::guid(id))))},{"Confirm",true}});
                }
                else result=Operations.Plan();
                co_await ui;
                if(!Closed)
                {
                    if(submit)Result.Text(result.value("Dismissed",false)?Text(L"The retained report was discarded locally. Nothing was submitted to WER.",L"已在本地丢弃保留的报告。未向 WER 提交任何内容。"):
                        result.value("Success",false)?Text(L"Windows Error Reporting accepted the request. Delivery to Microsoft is not confirmed.",L"Windows 错误报告已接受请求；尚未确认已发送给 Microsoft。"):
                        Text(L"Submission failed or its outcome is uncertain. No automatic retry was made.",L"提交失败或结果不确定。未自动重试。"));
                    else
                    {
                        if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL);
                        Plan=result;std::string summary="Runtime: "+result.at("RuntimeId").get<std::string>()+"\nReport: "+result.at("ReportId").get<std::string>()+
                            "\nRevision: "+result.at("Revision").dump()+
                            "\nMemory dump: "+(result.value("ContainsMemoryDump",false)?"present":"not reported")+
                            "\nGuest crash log: "+(result.value("ContainsGuestLog",false)?"present":"not reported");
                        Review.Text(winrt::to_hstring(summary)+L"\n"+(result.value("WaitingForCrashReport",false)?
                            Text(L"Waiting briefly for the final crash report. Refresh to inspect it; no submission has occurred.",L"正在短暂等待最终崩溃报告。请刷新后审查；尚未提交任何内容。"):
                            result.value("Available",false)?result.value("ReportAvailable",false)?
                            Text(L"Retained crash report ready for review.",L"已保留崩溃报告，可供审查。"):
                            Text(L"No crash report is retained for this runtime.",L"此运行实例未保留崩溃报告。"):
                            Text(L"This Windows build does not support WER submission.",L"此 Windows 版本不支持此 WER 提交接口。")));
                    }
                }
            }
            catch(winrt::hresult_error const& error){failure=error.message();}
            catch(std::exception const&){failure=L"Unable to inspect or submit this retained crash report.";}
            catch(...){failure=L"The diagnostic operation could not be completed.";}
            co_await ui;Busy=false;if(!Closed){if(!failure.empty())Result.Text(failure);Buttons();}
        }
    };
    auto state=std::make_shared<State>();state->Operations=std::move(operations);state->Plan=Json::object();state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
    std::weak_ptr<State> weak=state;state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(state->Text(L"VM crash report · WER",L"虚拟机崩溃报告 · WER")));
    state->Dialog.PrimaryButtonText(state->Text(L"Submit this report to WER",L"将此报告提交至 WER"));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    state->Dialog.SecondaryButtonText(state->Text(L"Discard retained report",L"丢弃保留的报告"));
    state->Refresh.Content(winrt::box_value(state->Text(L"Refresh report review",L"刷新报告审查")));state->Confirm.Content(winrt::box_value(state->Text(L"I consent to submit this specific report and possible memory dump to WER.",L"我同意向 WER 提交此份报告及可能包含的内存转储。")));
    Controls::TextBlock privacy;privacy.Text(state->Chinese?L"目标：Windows 错误报告 (WER)。Windows 策略可能将报告排队或传送给 Microsoft。报告可能包含虚拟机与客体标识、系统版本、错误检查参数、客体崩溃日志及内存转储；转储可能包含凭据和个人数据。NanaBox 无法保证仅在本地处理，也无法撤回已提交的报告。仅在明确确认此份报告后才会提交。":winrt::to_hstring(HcsWerReports::PrivacyNotice));
    privacy.TextWrapping(Xaml::TextWrapping::Wrap);state->Review.TextWrapping(Xaml::TextWrapping::Wrap);state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::StackPanel content;content.Spacing(12);content.MinWidth(380);content.MaxWidth(700);content.Children().Append(privacy);content.Children().Append(state->Review);content.Children().Append(state->Refresh);content.Children().Append(state->Confirm);content.Children().Append(state->Result);
    Controls::ScrollViewer scroll;scroll.MaxHeight(560);scroll.Content(content);state->Dialog.Content(scroll);Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,L"HcsWerReportDiagnostics");
    state->Refresh.Click([weak](auto const&,auto const&)->winrt::fire_and_forget{if(auto current=weak.lock())co_await current->Run(false);});
    state->Confirm.Checked([weak](auto const&,auto const&){if(auto current=weak.lock())current->Buttons();});state->Confirm.Unchecked([weak](auto const&,auto const&){if(auto current=weak.lock())current->Buttons();});
    state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs const& args)->winrt::fire_and_forget{args.Cancel(true);if(auto current=weak.lock())co_await current->Run(true);});
    state->Dialog.SecondaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs const& args)->winrt::fire_and_forget{args.Cancel(true);if(auto current=weak.lock())co_await current->Run(true,true);});
    auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto current=weak.lock()){current->Closed=true;current->Dialog.Hide();}});
    co_await state->Run(false);if(!state->Closed&&anchor.IsLoaded())co_await state->Dialog.ShowAsync();state->Closed=true;
}
}
