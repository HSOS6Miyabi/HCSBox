// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <functional>
#include <memory>
#include <string>
#include <Mile.Json.h>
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
    Button Query, Install, Eject, Upgrade, Uninstall, InstallSsh;
    TextBlock Status, Current;
    bool Busy = false, CanManage = false, Loaded = false;
    unsigned Revision = 0;
    bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;

    winrt::hstring Text(wchar_t const* en, wchar_t const* zh) const
    {
        return Chinese ? zh : en;
    }

    void Refresh()
    {
        Platform.IsEnabled(!Busy);
        Query.IsEnabled(!Busy);
        Install.IsEnabled(!Busy && Platform.SelectedIndex() >= 0);
        Eject.IsEnabled(!Busy);
        bool linuxGuest = Platform.SelectedIndex() == 0 || Platform.SelectedIndex() == 1;
        if (!linuxGuest) SshOptions.IsChecked(false);
        SshOptions.IsEnabled(!Busy && linuxGuest);
        SshTarget.IsEnabled(SshOptions.IsEnabled());
        std::wstring target(SshTarget.Text());
        auto separator = target.find(L'@');
        InstallSsh.IsEnabled(SshTarget.IsEnabled() && separator != std::wstring::npos &&
            separator > 0 && separator + 1 < target.size() && target.find_last_of(L'@') == separator &&
            target.front() != L'-' && target.find_first_of(L" \t\r\n") == std::wstring::npos);
        Upgrade.IsEnabled(!Busy && CanManage);
        Confirm.IsEnabled(Upgrade.IsEnabled());
        Uninstall.IsEnabled(Confirm.IsEnabled() && Confirm.IsChecked().Value());
    }

    void Reset()
    {
        CanManage = false;
        Confirm.IsChecked(false);
        Current.Text(L"");
        Status.Text(Text(L"Check the running guest for its version and available actions.",
                         L"请查询运行中的客体，查看工具版本和可用操作。"));
        Refresh();
    }

    static winrt::fire_and_forget Run(std::weak_ptr<GuestPackageView> weak, std::string action)
    {
        try
        {
            auto view = weak.lock();
            if (!view || !view->Loaded || view->Busy) co_return;
            if (action == "Uninstall" && !view->Uninstall.IsEnabled()) co_return;
            if (action == "Upgrade" && !view->Upgrade.IsEnabled()) co_return;
            auto ui = winrt::apartment_context();
            auto execute = view->Execute;
            auto revision = view->Revision;
            auto platform = winrt::unbox_value<winrt::hstring>(view->Platform.SelectedItem());
            auto argument = winrt::to_string(platform);
            if (action == "InstallSsh")
            {
                if (!view->InstallSsh.IsEnabled()) co_return;
                if (view->Platform.SelectedIndex() == 1) action = "InstallSshArm";
                argument = winrt::to_string(view->SshTarget.Text());
            }
            view->Busy = true;
            view->Reset();
            view->Status.Text(view->Text(L"Working…", L"正在处理…"));
            view.reset();

            co_await winrt::resume_background();
            winrt::hstring message, version, detected;
            bool managed = false, success = false;
            try
            {
                auto result = execute(action, argument);
                if (action == "Query")
                {
                    version = winrt::to_hstring(result.at("Version").get<std::string>());
                    detected = winrt::to_hstring(result.at("Platform").get<std::string>());
                    managed = result.at("Installed").get<bool>() && result.at("CanManage").get<bool>();
                }
                else message = winrt::to_hstring(result.at("Message").get<std::string>());
                success = true;
            }
            catch (winrt::hresult_error const& error) { message = error.message(); }
            catch (std::exception const& error) { message = winrt::to_hstring(error.what()); }
            catch (...) { message = winrt::hresult_error(winrt::to_hresult()).message(); }

            co_await ui;
            view = weak.lock();
            if (!view) co_return;
            view->Busy = false;
            if (!view->Loaded) co_return;
            if (revision != view->Revision)
            {
                view->Reset();
                co_return;
            }
            if (success && action == "Query")
            {
                std::wstring current(view->Text(L"Installed version: ", L"已安装版本："));
                current += version.c_str();
                current += L" · ";
                current += detected.c_str();
                view->Current.Text(current);
                view->CanManage = managed && detected == platform;
                message = detected != platform
                    ? view->Text(L"Select the detected platform and check again.", L"请选择检测到的平台并重新查询。")
                    : managed
                    ? view->Text(L"Upgrade and uninstall are available over VSOCK.", L"可通过 VSOCK 升级或卸载。")
                    : view->Text(L"To update this version, mount the ISO and run the installer in the guest.",
                                 L"请挂载 ISO 并在客体内运行安装程序，以更新此版本。");
            }
            else
            {
                auto hint = !success
                    ? (action == "Query"
                        ? view->Text(L"Guest Tool unavailable. ", L"无法连接到 Guest Tool。")
                        : view->Text(L"Request failed. Check the guest before retrying. ", L"请求失败，请检查客体状态后再试。"))
                    : action == "Install"
                    ? view->Text(L"ISO mounted. Run the installer in the guest, then eject the ISO. ",
                                 L"ISO 已挂载。请在客体内运行安装程序，完成后弹出 ISO。")
                    : view->Text(L"", L"");
                message = winrt::hstring(std::wstring(hint) + message.c_str());
            }
            view->Status.Text(message);
            view->Refresh();
        }
        catch (...) { /* The dispatcher may have shut down during the operation. */ }
    }

public:
    static void Append(winrt::Windows::UI::Xaml::Controls::StackPanel parent, Operation execute)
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
            if (auto state = weak.lock()) state->Confirm.IsChecked(false);
        });
        group.Children().Append(expand);
        group.Children().Append(body);

        auto addText = [&](TextBlock block) {
            block.TextWrapping(TextWrapping::Wrap);
            block.IsTextSelectionEnabled(true);
            body.Children().Append(block);
        };
        auto addButton = [&](Button button, char const* action, wchar_t const* en, wchar_t const* zh) {
            button.Content(winrt::box_value(view->Text(en, zh)));
            button.Click([weak, action](auto const&, auto const&) { Run(weak, action); });
            body.Children().Append(button);
        };
        view->Platform.Header(winrt::box_value(view->Text(L"Guest platform", L"客体平台")));
        for (auto value : {L"linux-amd64", L"linux-arm64", L"windows-x64"})
            view->Platform.Items().Append(winrt::box_value(winrt::hstring(value)));
        view->Platform.SelectedIndex(0);
        view->Platform.SelectionChanged([weak](auto const&, auto const&) {
            if (auto state = weak.lock()) state->Reset();
        });
        body.Children().Append(view->Platform);
        addButton(view->Query, "Query", L"Check version", L"查询版本");
        addText(view->Current);
        addText(view->Status);
        TextBlock note;
        note.Text(view->Text(L"For a new installation or an older version, mount the ISO and run the installer inside the guest.",
                             L"首次安装或更新旧版工具时，请挂载 ISO 并在客体内运行安装程序。"));
        addText(note);
        addButton(view->Install, "Install", L"Mount installer ISO", L"挂载安装 ISO");
        addButton(view->Eject, "Eject", L"Eject installer ISO", L"弹出安装 ISO");
        StackPanel sshBody;
        sshBody.Spacing(8);
        sshBody.Visibility(Visibility::Collapsed);
        view->SshOptions.Content(winrt::box_value(view->Text(L"Linux installation via SSH", L"通过 SSH 安装到 Linux")));
        view->SshOptions.Checked([sshBody](auto const&, auto const&) { sshBody.Visibility(Visibility::Visible); });
        view->SshOptions.Unchecked([sshBody](auto const&, auto const&) { sshBody.Visibility(Visibility::Collapsed); });
        body.Children().Append(view->SshOptions);
        TextBlock requirements;
        requirements.TextWrapping(TextWrapping::Wrap);
        requirements.Text(view->Text(
            L"Verify that the address belongs to this guest. The SSH host key must already be trusted. Use an existing SSH key that works without prompts and sign in as root or a user with passwordless sudo.",
            L"请确认地址属于此客体，且 SSH 主机密钥已受信任。请使用可免交互登录的现有 SSH 密钥，以 root 或可免密使用 sudo 的用户登录。"));
        sshBody.Children().Append(requirements);
        view->SshTarget.Header(winrt::box_value(view->Text(L"SSH destination", L"SSH 目标")));
        view->SshTarget.PlaceholderText(L"user@host");
        view->SshTarget.TextChanged([weak](auto const&, auto const&) {
            if (auto state = weak.lock()) state->Refresh();
        });
        sshBody.Children().Append(view->SshTarget);
        view->InstallSsh.Content(winrt::box_value(view->Text(L"Install via SSH", L"通过 SSH 安装")));
        view->InstallSsh.Click([weak](auto const&, auto const&) { Run(weak, "InstallSsh"); });
        sshBody.Children().Append(view->InstallSsh);
        body.Children().Append(sshBody);
        addButton(view->Upgrade, "Upgrade", L"Upgrade Guest Tool", L"升级 Guest Tool");
        TextBlock label;
        label.TextWrapping(TextWrapping::Wrap);
        label.Text(view->Text(L"I confirm removal of Guest Tool from this guest.", L"我确认从此客体卸载 Guest Tool。"));
        view->Confirm.Content(label);
        auto refresh = [weak](auto const&, auto const&) { if (auto state = weak.lock()) state->Refresh(); };
        view->Confirm.Checked(refresh);
        view->Confirm.Unchecked(refresh);
        body.Children().Append(view->Confirm);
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
    std::function<nlohmann::json(std::string const&, std::string const&)> execute)
{
    NanaBox::GuestPackageView::Append(panel, std::move(execute));
}
