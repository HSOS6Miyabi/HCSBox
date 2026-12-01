// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsGuestCrashManagement.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
    // The primary button is the sole confirmation. No native call occurs while
    // binding, inspecting capabilities, or opening/closing this dialog.
    inline winrt::Windows::Foundation::IAsyncAction ShowGuestCrashDiagnostics(
        winrt::Windows::UI::Xaml::FrameworkElement anchor,GuestCrashViewOperations operations)
    {
        namespace Controls=winrt::Windows::UI::Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!operations.Bind||!operations.Execute)co_return;
        bool chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        auto ui=winrt::apartment_context();co_await winrt::resume_background();
        auto binding=operations.Bind();auto runtime=CanonicalNativeCheckpointId(binding.at("RuntimeId").get<std::string>());
        auto inspected=operations.Execute({{"Version",1},{"Action","Inspect"},{"ExpectedRuntimeId",runtime}});
        co_await ui;if(!anchor.IsLoaded())co_return;
        Controls::ContentDialog dialog;dialog.XamlRoot(anchor.XamlRoot());
        dialog.Title(winrt::box_value(chinese?L"客体崩溃诊断（NMI）":L"Guest crash diagnosis (NMI)"));
        dialog.CloseButtonText(chinese?L"取消":L"Cancel");dialog.DefaultButton(Controls::ContentDialogButton::Close);
        bool enabled=inspected.value("CrashExportPresent",false)&&inspected.value("State",std::string())=="Running"&&!inspected.value("Submitted",true);
        if(enabled)dialog.PrimaryButtonText(chinese?L"确认发送 NMI，可能崩溃客体":L"Confirm NMI: may crash guest");
        Controls::TextBlock text;text.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);text.MaxWidth(560);
        std::wstring warning=chinese?L"此危险诊断操作会向所选客体发送不可屏蔽中断（NMI），可能导致崩溃、重启和未保存数据丢失。转储是否生成取决于客体设置；成功返回不代表已生成转储。每个运行时仅允许提交一次；超时或失败后不会自动重试。\n\n":L"This dangerous diagnostic sends a non-maskable interrupt (NMI) to the selected guest. It may crash or restart the guest and lose unsaved data. Dump creation depends on guest configuration; native success does not verify a dump. Only one submission is permitted per runtime; timeout or failure never triggers automatic retry.\n\n";
        warning+=L"Runtime: "+std::wstring(winrt::to_hstring(runtime).c_str());
        if(!enabled)warning+=chinese?L"\n此客体当前不支持提交或已提交。":L"\nSubmission is unavailable for this guest or was already attempted.";
        text.Text(warning);dialog.Content(text);
        auto result=co_await dialog.ShowAsync();
        if(result!=Controls::ContentDialogResult::Primary||!anchor.IsLoaded())co_return;
        Json request={{"Version",1},{"Action","Crash"},{"ExpectedRuntimeId",runtime},
            {"ExpectedRevision",inspected.at("Revision")},{"ConfirmGuestCrash",true}};
        winrt::hstring outcome;
        try{co_await winrt::resume_background();auto report=operations.Execute(request);outcome=winrt::to_hstring(report.dump(2));}
        catch(winrt::hresult_error const& error){outcome=error.message();}
        catch(std::exception const& error){outcome=winrt::to_hstring(error.what());}
        co_await ui;if(!anchor.IsLoaded())co_return;
        Controls::ContentDialog report;report.XamlRoot(anchor.XamlRoot());report.Title(winrt::box_value(chinese?L"诊断请求结果":L"Diagnostic request result"));
        report.CloseButtonText(chinese?L"关闭":L"Close");Controls::TextBox output;output.IsReadOnly(true);output.AcceptsReturn(true);output.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);output.Text(outcome);output.MaxHeight(420);report.Content(output);
        co_await report.ShowAsync();
    }
}
