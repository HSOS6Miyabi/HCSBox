// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <functional>
#include <memory>
#include <string>
#include <Mile.Json.h>
#include "GuestSetupPlan.h"
#include "GuestMaintenanceViewState.h"
#include "GuestPackageSsh.h"
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>

namespace NanaBox
{
class GuestPackageView
{
    using Button = winrt::Windows::UI::Xaml::Controls::Button;
    using TextBlock = winrt::Windows::UI::Xaml::Controls::TextBlock;
    using Operation = std::function<nlohmann::json(std::string const&, std::string const&)>;
    Operation Execute;
    winrt::Windows::UI::Xaml::Controls::ComboBox Platform;
    winrt::Windows::UI::Xaml::Controls::CheckBox Confirm;
    winrt::Windows::UI::Xaml::Controls::Primitives::ToggleButton SshOptions;
    winrt::Windows::UI::Xaml::Controls::TextBox SshTarget;
    Button Query, InspectNativeSetup, InspectMedia, QuickInstall, Install, Eject, Uninstall, InstallSsh;
    winrt::Windows::UI::Xaml::Controls::ProgressBar Progress;
    winrt::Windows::UI::Xaml::Controls::CheckBox VerifiedDestination;
    bool AwaitingResult = false;
    bool MaintenanceUnconfirmed = false;
    bool MediaUnconfirmed = false;
    bool MaintenanceReceiptPending = false;
    TextBlock Status, Current;
    bool Busy = false, CanManage = false, Loaded = false;
    unsigned Revision = 0;
    bool MediaOnly() const
    {
        return Platform.SelectedIndex() == GuestPlatformIndex("windows-arm64");
    }
    bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;

    winrt::hstring Text(wchar_t const* en, wchar_t const* zh) const
    {
        return Chinese ? zh : en;
    }

    winrt::hstring MaintenanceHint(bool installed, std::string const& reason) const
    {
        if (reason == "PowerShellMissing")
            return Text(L"Remote maintenance needs PowerShell 7 x64 in the guest's default installation folder.",
                        L"远程维护需要在 Windows 客体的默认目录安装 PowerShell 7 x64。");
        if (reason == "PowerShellIncompatible")
            return Text(L"Could not verify the x64 PowerShell executable in the guest's default folder. Repair PowerShell 7 x64, or use the installer DVD with a supported native setup.",
                        L"无法核实客体默认目录中的 x64 PowerShell 可执行文件。请修复 PowerShell 7 x64，或使用光盘中的受支持原生安装器。");
        if (reason == "PythonMissing")
            return Text(L"Install Python 3 in the guest, then check again.", L"请在客体中安装 Python 3 后重新查询。");
        if (reason == "ManagerUnavailable")
            return Text(L"The guest's service manager is unavailable. Check systemd and systemctl.",
                        L"客体服务管理器不可用，请检查 systemd 和 systemctl。");
        if (reason == "NotPrivileged")
            return Text(L"Start Guest Tool with its installed service account, then check again.",
                        L"请使用安装时配置的服务账户启动 Guest Tool 后重新查询。");
        if (reason == "StateUnavailable" || reason == "InstalledFilesInvalid")
            return Text(L"Check Guest Tool's installation and state directory before repairing it from the DVD.",
                        L"请检查 Guest Tool 的安装及状态目录，再通过安装光盘修复。");
        if (reason == "MaintenanceUnitMissing")
            return Text(L"Use the DVD or trusted SSH once to install the maintenance service.",
                        L"请先通过安装光盘或受信任的 SSH 补装维护服务。");
        if (reason == "MaintenanceUnitNotEffective")
            return Text(L"Check the installed maintenance unit, any overrides, and whether systemd needs to reload.",
                        L"请检查已安装的维护单元、覆盖配置，以及 systemd 是否需要重新加载。");
        if (reason == "UnsupportedInstall")
            return Text(L"This installation does not support remote maintenance. Use the installer DVD.",
                        L"当前安装方式不支持远程维护，请使用安装光盘。");
        if (!installed)
            return Text(L"The guest did not report an installed Guest Tool. Check inside the guest before using the installer DVD.",
                        L"客体未报告已安装 Guest Tool。请先在客体内核实，再使用安装光盘。");
        return Text(L"This Guest Tool needs a manual update from the installer DVD.",
                    L"此版本的 Guest Tool 需要通过安装光盘手动更新。");
    }

    void Refresh()
    {
        Progress.IsIndeterminate(Busy);
        Progress.Visibility(Busy ? winrt::Windows::UI::Xaml::Visibility::Visible :
                                   winrt::Windows::UI::Xaml::Visibility::Collapsed);
        Platform.IsEnabled(!Busy && !MediaUnconfirmed && !MaintenanceUnconfirmed && !MaintenanceReceiptPending);
        QuickInstall.IsEnabled(!Busy && !MediaUnconfirmed && !AwaitingResult && Platform.SelectedIndex() >= 0);
        Query.IsEnabled(!Busy && !MediaOnly());
        InspectNativeSetup.IsEnabled(!Busy && Platform.SelectedIndex()==GuestPlatformIndex("windows-x64"));
        InspectMedia.IsEnabled(!Busy);
        QuickInstall.Content(winrt::box_value(MediaOnly()
            ? Text(L"Mount Windows ARM64 installer DVD", L"挂载 Windows ARM64 安装光盘")
            : Text(L"One-click install or update", L"一键安装或更新")));
        Install.IsEnabled(!Busy && !MediaUnconfirmed && !AwaitingResult && Platform.SelectedIndex() >= 0);
        Eject.IsEnabled(!Busy && !MediaUnconfirmed && !MaintenanceUnconfirmed && !MaintenanceReceiptPending);
        bool linuxGuest = Platform.SelectedIndex() == 0 || Platform.SelectedIndex() == 1;
        if (!linuxGuest) SshOptions.IsChecked(false);
        SshOptions.IsEnabled(!Busy && !MediaUnconfirmed && linuxGuest);
        SshTarget.IsEnabled(SshOptions.IsEnabled() && SshOptions.IsChecked().Value() && !AwaitingResult);
        VerifiedDestination.IsEnabled(SshTarget.IsEnabled());
        InstallSsh.IsEnabled(SshTarget.IsEnabled() && VerifiedDestination.IsChecked().Value() &&
            NanaBoxSsh::ValidTarget(winrt::to_string(SshTarget.Text())));
        Confirm.IsEnabled(!Busy && !MediaUnconfirmed && CanManage && !AwaitingResult && !MediaOnly());
        Uninstall.IsEnabled(Confirm.IsEnabled() && Confirm.IsChecked().Value());
    }

    void Reset()
    {
        CanManage = false;
        Confirm.IsChecked(false);
        Current.Text(L"");
        VerifiedDestination.IsChecked(false);
        Status.Text(MediaUnconfirmed
            ? Text(L"Check the previous installer DVD request before changing the guest.", L"请先检查上次安装光盘请求。")
            : AwaitingResult
            ? Text(L"Check the previous maintenance result before continuing.", L"请先查询上次维护结果。")
            : MediaOnly()
                ? Text(L"Windows ARM64 uses DVD only. Open the native installer inside the guest.",
                       L"Windows ARM64 仅支持光盘安装。请在客体中打开原生安装器。")
                : Text(L"Confirm the guest platform before first installation.", L"首次安装前，请确认上方的客体系统和架构。"));
        Refresh();
    }

    static winrt::fire_and_forget Run(std::weak_ptr<GuestPackageView> weak, std::string action)
    {
        try
        {
            auto view = weak.lock();
            if (!view || !view->Loaded || view->Busy) co_return;
            if ((view->MaintenanceUnconfirmed || view->MaintenanceReceiptPending || view->MediaUnconfirmed) &&
                action != "Query" && action != "InspectMedia" && action != "InspectNativeSetup") co_return;
            if (action == "InspectNativeSetup" && !view->InspectNativeSetup.IsEnabled()) co_return;
            if (action == "Uninstall" && !view->Uninstall.IsEnabled()) co_return;
            if (action == "Query" && !view->Query.IsEnabled()) co_return;
            if (action == "QuickInstall" && !view->QuickInstall.IsEnabled()) co_return;
            if (action == "Install" && !view->Install.IsEnabled()) co_return;
            auto ui = winrt::apartment_context();
            auto execute = view->Execute;
            auto revision = view->Revision;
            auto argument = view->Platform.SelectedIndex() < 0 ? std::string() :
                winrt::to_string(winrt::unbox_value<winrt::hstring>(view->Platform.SelectedItem()));
            if (action == "InstallSsh")
            {
                if (!view->InstallSsh.IsEnabled()) co_return;
                if (view->Platform.SelectedIndex() == 1) action = "InstallSshArm";
                argument = winrt::to_string(view->SshTarget.Text());
            }
            view->Busy = true;
            view->Reset();
            view->Status.Text(action == "QuickInstall" && !view->MediaOnly()
                ? view->Text(L"Checking the guest and preparing the verified package…", L"正在查询客体并准备经校验的安装包…")
                : view->Text(L"Working…", L"正在处理…"));
            view.reset();

            co_await winrt::resume_background();
            winrt::hstring message, version, detected;
            bool installed = false, managed = false, success = false, pending = false, unconfirmed = false;
            bool pendingReceipt = false, mediaStatusReturned = false, mediaUnconfirmed = false, uploadActive = false;
            std::string reason, lastResult, receiptState;
            try
            {
                auto result = execute(action, argument);
                unconfirmed = result.value("MaintenanceUnconfirmed", false);
                mediaStatusReturned = result.contains("MediaUnconfirmed");
                mediaUnconfirmed = result.value("MediaUnconfirmed", false);
                if (action == "Query")
                {
                    version = winrt::to_hstring(result.at("Version").get<std::string>());
                    detected = winrt::to_hstring(result.at("Platform").get<std::string>());
                    installed = result.at("Installed").get<bool>();
                    managed = installed && result.at("CanManage").get<bool>();
                    reason = result.value("CannotManageReason", std::string());
                    uploadActive = reason == "Busy" && result.value("MaintenanceUploadActive", false);
                    lastResult = result.value("LastResult", std::string());
                    receiptState = result.value("MaintenanceReceiptState", std::string());
                    pendingReceipt = receiptState == "Unknown";
                    pending = pendingReceipt || lastResult == "Pending" || reason == "Busy";
                }
                else
                {
                    message = winrt::to_hstring(result.at("Message").get<std::string>());
                    pendingReceipt = result.value("MaintenanceReceiptPending", false);
                    pending = pendingReceipt || result.value("MaintenanceAccepted", false) ||
                        result.value("MaintenancePending", false);
                }
                success = true;
            }
            catch (winrt::hresult_error const& error) { message = error.message(); }
            catch (std::exception const& error) { message = winrt::to_hstring(error.what()); }
            catch (...) { message = winrt::hresult_error(winrt::to_hresult()).message(); }

            co_await ui;
            view = weak.lock();
            if (!view) co_return;
            view->Busy = false;
            view->MaintenanceUnconfirmed |= unconfirmed;
            if (mediaStatusReturned) view->MediaUnconfirmed = mediaUnconfirmed;
            if (pendingReceipt) view->MaintenanceReceiptPending = true;
            // A result can arrive after Unloaded or an intervening view revision.
            // Keep positive pending evidence before discarding stale presentation.
            // Only a current Query can replace AwaitingResult with a settled result.
            view->AwaitingResult = RetainGuestMaintenanceWait(
                view->AwaitingResult, success, pending,
                view->MaintenanceUnconfirmed, view->MaintenanceReceiptPending);
            if (!view->Loaded) co_return;
            if (revision != view->Revision)
            {
                view->Reset();
                co_return;
            }
            if (success && action == "Query")
            {
                if (receiptState == "Success" || receiptState == "Failed") view->MaintenanceReceiptPending = false;
                view->AwaitingResult = pending || view->MaintenanceUnconfirmed || view->MaintenanceReceiptPending;
                view->Platform.SelectedIndex(GuestPlatformIndex(winrt::to_string(detected)));
                std::wstring current(installed
                    ? view->Text(L"Installed version: ", L"已安装版本：")
                    : view->Text(L"Responding version (not reported installed): ", L"响应版本（未报告已安装）："));
                current += version.c_str();
                current += L" · ";
                current += detected.c_str();
                if (!view->MaintenanceUnconfirmed && receiptState.empty() && !view->MaintenanceReceiptPending && lastResult == "Success") current += view->Text(L" · Last recorded maintenance: success", L" · 最近的维护记录：成功").c_str();
                if (!view->MaintenanceUnconfirmed && receiptState.empty() && !view->MaintenanceReceiptPending && lastResult == "Failed") current += view->Text(L" · Last recorded maintenance: failure", L" · 最近的维护记录：失败").c_str();
                view->Current.Text(current);
                view->CanManage = managed && !pending;
                message = view->MaintenanceUnconfirmed
                    ? view->Text(L"Version read back. The previous request is still unconfirmed. Verify inside the original guest before reopening these controls.",
                                 L"已查询版本，但上次请求仍未确认。请先在原客体内确认，再重新打开此处。")
                    : receiptState == "Success"
                    ? view->Text(L"This guest maintenance job reported success. Verify the expected service or files in the guest.",
                                 L"本次客体维护任务报告成功。请在客体内核实预期服务或文件。")
                    : receiptState == "Failed"
                    ? view->Text(L"This guest maintenance job reported failure. Verify rollback in the guest before retrying.",
                                 L"本次客体维护任务报告失败。重试前请在客体内核实回滚结果。")
                    : view->MaintenanceReceiptPending
                    ? view->Text(L"The acknowledged maintenance job has no verified result yet. Check again or verify in the original guest.",
                                 L"已受理的维护任务尚无可核实的结果。请再次查询，或在原客体内核实。")
                    : uploadActive
                    ? view->Text(L"A Guest Tool package upload is active. Check again after the upload finishes or expires.",
                                 L"Guest Tool 安装包正在上传。请在上传完成或超时后重新查询。")
                    : pending
                    ? view->Text(L"Maintenance in progress. Check again after the service restarts.",
                                 L"维护正在进行中，请在服务重启后再次查询。")
                    : managed
                    ? view->Text(L"One-click update is available without a DVD.", L"可直接一键更新，无需挂载光盘。")
                    : view->MaintenanceHint(installed, reason);
                if (view->MediaUnconfirmed) message = view->Text(L"Version read back. Use Check installer DVD; version information cannot confirm that request.",
                    L"已查询版本。请使用“检查安装光盘”；版本信息不能确认光盘请求。");
            }
            else if (success)
            {
                if (pending) view->AwaitingResult = true;
            }
            else
            {
                auto hint = view->MaintenanceUnconfirmed
                    ? view->Text(L"The previous maintenance request remains unconfirmed. Verify inside the original guest. ",
                                 L"上次维护请求的结果仍未确认。请在原客体内核实。")
                    : view->MaintenanceReceiptPending
                    ? view->Text(L"The acknowledged maintenance job still has no verified result. Verify in the original guest. ",
                                 L"已受理的维护任务仍无可核实的结果。请在原客体内确认。")
                    : action == "Query" || action == "QuickInstall"
                    ? view->Text(L"Check the running guest before retrying. For a first install, you can mount the DVD in More options. ",
                                 L"重试前请先检查客体状态。首次安装也可在“更多选项”中直接挂载光盘。")
                    : view->Text(L"Request failed. Check the guest before retrying. ", L"请求失败，请检查客体状态后再试。");
                message = winrt::hstring(std::wstring(hint) + message.c_str());
            }
            view->Status.Text(message);
            view->Refresh();
        }
        catch (...) { /* The dispatcher may have shut down during the operation. */ }
    }

public:
    static void Append(winrt::Windows::UI::Xaml::Controls::StackPanel parent, Operation execute, int initialPlatform)
    {
        using namespace winrt::Windows::UI::Xaml;
        using namespace winrt::Windows::UI::Xaml::Controls;
        auto view = std::make_shared<GuestPackageView>();
        view->Execute = std::move(execute);
        std::weak_ptr<GuestPackageView> weak = view;
        StackPanel group, body;
        group.Margin({0, 12, 0, 12});
        group.Spacing(8);
        body.Spacing(8);
        body.Visibility(Visibility::Collapsed);
        Primitives::ToggleButton expand;
        expand.HorizontalAlignment(HorizontalAlignment::Stretch);
        expand.Content(winrt::box_value(view->Text(L"Guest Tool · Installation and updates", L"Guest Tool · 安装和更新")));
        expand.Checked([body](auto const&, auto const&) { body.Visibility(Visibility::Visible); });
        expand.Unchecked([body, weak](auto const&, auto const&) {
            body.Visibility(Visibility::Collapsed);
            if (auto state = weak.lock())
            {
                state->Confirm.IsChecked(false);
                state->VerifiedDestination.IsChecked(false);
            }
        });
        group.Children().Append(expand);
        group.Children().Append(body);

        StackPanel targetPanel = body;
        auto addText = [&](TextBlock block) {
            block.TextWrapping(TextWrapping::Wrap);
            block.IsTextSelectionEnabled(true);
            targetPanel.Children().Append(block);
        };
        auto addButton = [&](Button button, char const* action, wchar_t const* en, wchar_t const* zh) {
            button.Content(winrt::box_value(view->Text(en, zh)));
            button.Click([weak, action](auto const&, auto const&) { Run(weak, action); });
            targetPanel.Children().Append(button);
        };
        view->Platform.Header(winrt::box_value(view->Text(L"Guest platform", L"客体平台")));
        for (auto value : {L"linux-amd64", L"linux-arm64", L"windows-x64", L"windows-arm64"})
            view->Platform.Items().Append(winrt::box_value(winrt::hstring(value)));
        if (initialPlatform == GuestPlatformIndex("windows-x64"))
        {
            SYSTEM_INFO native{};
            ::GetNativeSystemInfo(&native);
            if (native.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64)
                initialPlatform = GuestPlatformIndex("windows-arm64");
        }
        view->Platform.SelectedIndex(initialPlatform);
        view->Platform.SelectionChanged([weak](auto const&, auto const&) {
            if (auto state = weak.lock()) state->Reset();
        });
        body.Children().Append(view->Platform);
        TextBlock note;
        note.Text(view->Text(
            L"Update the detected Guest Tool over VSOCK. For a new or older guest, mount a verified DVD and finish installation inside the guest.",
            L"检测到支持维护的 Guest Tool 时，通过 VSOCK 直接更新。首次安装或版本过旧时，将挂载已校验的光盘，请在客体内完成安装。"));
        addText(note);
        addButton(view->QuickInstall, "QuickInstall", L"One-click install or update", L"一键安装或更新");
        auto resources = Application::Current().Resources();
        auto accent = winrt::box_value(L"AccentButtonStyle");
        if (resources.HasKey(accent)) view->QuickInstall.Style(resources.Lookup(accent).as<Style>());
        body.Children().Append(view->Progress);
        addText(view->Status);
        addText(view->Current);
        addButton(view->Query, "Query", L"Check version and result", L"查询版本和维护结果");
        addButton(view->InspectNativeSetup, "InspectNativeSetup", L"Check native installer eligibility", L"检查原生安装条件");
        addButton(view->InspectMedia, "InspectMedia", L"Check installer DVD", L"检查安装光盘");
        addButton(view->Eject, "Eject", L"Eject installer DVD", L"弹出安装光盘");
        Primitives::ToggleButton more;
        more.Content(winrt::box_value(view->Text(L"More options", L"更多选项")));
        StackPanel advanced;
        advanced.Spacing(8);
        advanced.Visibility(Visibility::Collapsed);
        more.Checked([advanced](auto const&, auto const&) { advanced.Visibility(Visibility::Visible); });
        more.Unchecked([advanced, weak](auto const&, auto const&) {
            advanced.Visibility(Visibility::Collapsed);
            if (auto state = weak.lock())
            {
                state->Confirm.IsChecked(false);
                state->VerifiedDestination.IsChecked(false);
            }
        });
        body.Children().Append(more);
        body.Children().Append(advanced);
        targetPanel = advanced;
        addButton(view->Install, "Install", L"Mount installer DVD only", L"仅挂载安装光盘");
        StackPanel sshBody;
        sshBody.Spacing(8);
        sshBody.Visibility(Visibility::Collapsed);
        view->SshOptions.Content(winrt::box_value(view->Text(L"Linux installation via SSH", L"通过 SSH 安装到 Linux")));
        view->SshOptions.Checked([sshBody](auto const&, auto const&) { sshBody.Visibility(Visibility::Visible); });
        view->SshOptions.Unchecked([sshBody](auto const&, auto const&) { sshBody.Visibility(Visibility::Collapsed); });
        advanced.Children().Append(view->SshOptions);
        TextBlock requirements;
        requirements.TextWrapping(TextWrapping::Wrap);
        requirements.Text(view->Text(
            L"Verify that the address belongs to this guest. The SSH host key must already be trusted. Use an existing SSH key that works without prompts and sign in as root or a user with passwordless sudo.",
            L"请确认地址属于此客体，且 SSH 主机密钥已受信任。请使用可免交互登录的现有 SSH 密钥，以 root 或可免密使用 sudo 的用户登录。"));
        sshBody.Children().Append(requirements);
        view->SshTarget.Header(winrt::box_value(view->Text(L"SSH destination", L"SSH 目标")));
        view->SshTarget.PlaceholderText(L"user@host");
        view->SshTarget.TextChanged([weak](auto const&, auto const&) {
            if (auto state = weak.lock())
            {
                state->VerifiedDestination.IsChecked(false);
                state->Refresh();
            }
        });
        sshBody.Children().Append(view->SshTarget);
        view->VerifiedDestination.Content(winrt::box_value(view->Text(
            L"I verified that this SSH destination is the intended guest.",
            L"我已确认 SSH 地址对应目标客体。")));
        sshBody.Children().Append(view->VerifiedDestination);
        view->InstallSsh.Content(winrt::box_value(view->Text(L"Install via SSH", L"通过 SSH 安装")));
        view->InstallSsh.Click([weak](auto const&, auto const&) { Run(weak, "InstallSsh"); });
        sshBody.Children().Append(view->InstallSsh);
        advanced.Children().Append(sshBody);
        TextBlock label;
        label.TextWrapping(TextWrapping::Wrap);
        label.Text(view->Text(L"I confirm removal of Guest Tool from this guest.", L"我确认从此客体卸载 Guest Tool。"));
        view->Confirm.Content(label);
        auto refresh = [weak](auto const&, auto const&) { if (auto state = weak.lock()) state->Refresh(); };
        view->SshOptions.Checked(refresh);
        view->SshOptions.Unchecked([weak](auto const&, auto const&) {
            if (auto state = weak.lock())
            {
                state->VerifiedDestination.IsChecked(false);
                state->Refresh();
            }
        });
        view->VerifiedDestination.Checked(refresh);
        view->VerifiedDestination.Unchecked(refresh);
        view->Confirm.Checked(refresh);
        view->Confirm.Unchecked(refresh);
        advanced.Children().Append(view->Confirm);
        addButton(view->Uninstall, "Uninstall", L"Uninstall Guest Tool", L"卸载 Guest Tool");

        // Only the outer group owns the state. The state holds no reference to the group.
        group.Loaded([view](auto const&, auto const&) {
            view->Loaded = true;
            view->Reset();
        });
        group.Unloaded([weak](auto const&, auto const&) {
            if (auto state = weak.lock())
            {
                state->Loaded = false;
                ++state->Revision;
            }
        });
        parent.Children().Append(group);
    }
};
}

inline void AppendGuestPackageView(winrt::Windows::UI::Xaml::Controls::StackPanel panel,
    std::function<nlohmann::json(std::string const&, std::string const&)> execute, int initialPlatform)
{
    NanaBox::GuestPackageView::Append(panel, std::move(execute), initialPlatform);
}
