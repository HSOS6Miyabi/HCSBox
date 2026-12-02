// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciNative.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <memory>

namespace NanaBox
{
    class VirtualPciView
    {
        using Panel = winrt::Windows::UI::Xaml::Controls::StackPanel;
        using TextBox = winrt::Windows::UI::Xaml::Controls::TextBox;
        using ComboBox = winrt::Windows::UI::Xaml::Controls::ComboBox;
        using Button = winrt::Windows::UI::Xaml::Controls::Button;
        using TextBlock = winrt::Windows::UI::Xaml::Controls::TextBlock;
        using CheckBox = winrt::Windows::UI::Xaml::Controls::CheckBox;
        struct FunctionRow { Panel Container; TextBox Path, Function; ComboBox P2P; TextBlock Identity; bool Removed = false; };
    public:
        struct DeviceRow
        {
            Panel Container, Functions; TextBox InstanceId; ComboBox Numa;
            std::vector<std::shared_ptr<FunctionRow>> Rows;
            bool Removed = false;
            std::size_t NavigationId = 0;
        };
        Panel Root, Overview, DeviceList;
        std::vector<std::shared_ptr<DeviceRow>> Rows;
        std::function<void()> OnChanged;
    private:
        CheckBox Enabled;
        TextBox AdmissionStatus;
        std::size_t NextId = 0;
        static wchar_t const* T(wchar_t const* en, wchar_t const* zh)
        { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? zh : en; }
        static void Name(winrt::Windows::UI::Xaml::DependencyObject const& object, wchar_t const* name)
        { winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(object, name); }
        static TextBox Text(Panel const& parent, wchar_t const* title, std::string const& initial)
        {
            TextBox box; box.Header(winrt::box_value(title)); Name(box, title); box.Text(winrt::to_hstring(initial)); parent.Children().Append(box); return box;
        }
        static ComboBox Flag(Panel const& parent, wchar_t const* title, std::optional<bool> value)
        {
            ComboBox box; box.Header(winrt::box_value(title)); Name(box, title);
            for (auto text : {T(L"HCS default (omitted)", L"HCS 默认（省略）"), T(L"Disabled", L"禁用"), T(L"Enabled", L"启用")}) box.Items().Append(winrt::box_value(text));
            box.SelectedIndex(value ? (*value ? 2 : 1) : 0); parent.Children().Append(box); return box;
        }
        static std::optional<bool> FlagValue(ComboBox const& box)
        {
            if (box.SelectedIndex() == 0) return {};
            if (box.SelectedIndex() == 1) return false;
            if (box.SelectedIndex() == 2) return true;
            throw std::invalid_argument("Select a VirtualPci flag value");
        }
        static void Note(Panel const& parent, wchar_t const* text)
        { TextBlock note; note.Text(text); note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap); parent.Children().Append(note); }
        void Changed() { if (OnChanged) OnChanged(); }
        void AddFunction(std::shared_ptr<DeviceRow> const& device, VirtualPciFunctionConfiguration const& value)
        {
            auto row = std::make_shared<FunctionRow>(); row->Container.Spacing(6);
            row->Path = Text(row->Container, T(L"Host DeviceInstancePath", L"主机 DeviceInstancePath"), value.DeviceInstancePath);
            row->Function = Text(row->Container, T(L"Virtual function (0–65535)", L"虚拟功能号（0–65535）"), std::to_string(value.VirtualFunction));
            row->P2P = Flag(row->Container, T(L"Direct translated P2P (schema 2.4)", L"直接转换 P2P（schema 2.4）"), value.AllowDirectTranslatedP2P);
            row->Identity.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap); row->Container.Children().Append(row->Identity);
            Button inspect; inspect.Content(winrt::box_value(T(L"Read local device identity", L"读取本机设备身份")));
            std::weak_ptr<FunctionRow> weak = row;
            inspect.Click([weak](auto const&, auto const&)
            {
                if (auto item = weak.lock())
                {
                    try
                    {
                        VirtualPciConfiguration configuration; configuration.Configured = true;
                        VirtualPciDeviceConfiguration device; device.Functions.push_back({winrt::to_string(item->Path.Text()), 0, {}});
                        configuration.Devices.emplace("identity", std::move(device));
                        VirtualPciReadOnlyAdmission admission(configuration);
                        item->Identity.Text(winrt::to_hstring(admission.Ledger().dump(2)));
                    }
                    catch (std::exception const& error) { item->Identity.Text(winrt::to_hstring(error.what())); }
                    catch (winrt::hresult_error const& error) { item->Identity.Text(error.message()); }
                }
            });
            row->Container.Children().Append(inspect);
            row->Path.TextChanged([weak](auto const&, auto const&) { if (auto item = weak.lock()) item->Identity.Text(L""); });
            Button remove; remove.Content(winrt::box_value(T(L"Remove function", L"移除功能")));
            remove.Click([weak](auto const&, auto const&) { if (auto item = weak.lock()) { item->Removed = true; item->Container.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed); } });
            row->Container.Children().Append(remove); device->Functions.Children().Append(row->Container); device->Rows.push_back(row);
        }
        void AddDevice(std::string const& id, VirtualPciDeviceConfiguration const& value)
        {
            auto row = std::make_shared<DeviceRow>(); row->NavigationId = NextId++; row->Container.Spacing(8);
            row->InstanceId = Text(row->Container, T(L"Virtual PCI instance ID", L"虚拟 PCI 实例 ID"), id);
            row->Numa = Flag(row->Container, T(L"Propagate NUMA affinity (experimental schema 2.11)", L"传递 NUMA 关联（实验 schema 2.11）"), value.PropagateNumaAffinity);
            row->Container.Children().Append(row->Functions);
            for (auto const& function : value.Functions) AddFunction(row, function);
            std::weak_ptr<DeviceRow> weak = row;
            row->InstanceId.TextChanged([this](auto const&, auto const&) { Changed(); });
            Button add; add.Content(winrt::box_value(T(L"Add function", L"添加功能")));
            add.Click([this, weak](auto const&, auto const&) { if (auto item = weak.lock()) AddFunction(item, {}); }); row->Container.Children().Append(add);
            Button remove; remove.Content(winrt::box_value(T(L"Remove PCI instance", L"移除 PCI 实例")));
            remove.Click([this, weak](auto const&, auto const&) { if (auto item = weak.lock()) { item->Removed = true; item->Container.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed); Changed(); } });
            row->Container.Children().Append(remove); DeviceList.Children().Append(row->Container); Rows.push_back(row);
        }
    public:
        explicit VirtualPciView(VirtualPciConfiguration const& value)
        {
            Root.Spacing(10); Overview.Spacing(8);
            Enabled.Content(winrt::box_value(T(L"Configure virtual PCI", L"配置虚拟 PCI"))); Enabled.IsChecked(value.Configured); Overview.Children().Append(Enabled);
            Note(Overview, T(L"Configuration is saved for the next creation. Prepare host resources externally. NanaBox checks the native assignable-device catalogue and HCS schema before creation; missing or unsupported resources are refused. NanaBox never disables, dismounts or mounts host devices.", L"配置保存供下次创建使用。请在外部准备主机资源。创建前 NanaBox 检查本机可分配设备目录和 HCS schema；缺失或不支持的资源将被拒绝。NanaBox 不会禁用、卸载或挂载主机设备。"));
            Note(Overview, T(L"Read-only identity capture proves only which present local devnode was resolved. It does not prove isolation, preparation or DDA support. Experimental NUMA settings do not imply host support.", L"只读身份读取仅确认解析到的当前本机设备节点，不证明隔离、准备状态或 DDA 支持。实验 NUMA 设置不代表主机支持。"));
            Button add; add.Content(winrt::box_value(T(L"Add virtual PCI instance", L"添加虚拟 PCI 实例")));
            add.Click([this](auto const&, auto const&)
            {
                GUID id{}; winrt::check_hresult(::CoCreateGuid(&id));
                VirtualPciDeviceConfiguration device; device.Functions.emplace_back();
                Enabled.IsChecked(true); AddDevice(winrt::to_string(winrt::to_hstring(winrt::guid(id))), device); Changed();
            });
            Overview.Children().Append(add); Root.Children().Append(Overview); Root.Children().Append(DeviceList);
            AdmissionStatus.IsReadOnly(true); AdmissionStatus.AcceptsReturn(true); AdmissionStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            AdmissionStatus.MaxHeight(240); Name(AdmissionStatus, T(L"Virtual PCI admission ledger", L"虚拟 PCI 准入台账"));
            Button check; check.Content(winrt::box_value(T(L"Check native host admission", L"检查本机资源准入")));
            check.Click([this](auto const&, auto const&) -> winrt::fire_and_forget
            {
                auto output = AdmissionStatus; auto ui = winrt::apartment_context();
                VirtualPciConfiguration configuration;
                try { configuration = Read(); }
                catch (std::exception const& error) { output.Text(winrt::to_hstring(error.what())); co_return; }
                output.Text(T(L"Reading host admission…", L"正在读取主机准入状态…"));
                co_await winrt::resume_background();
                nlohmann::json ledger;
                try { VirtualPciPreparedDevices admission(configuration, ValidateVirtualPci(configuration)); ledger = admission.Ledger(); }
                catch (winrt::hresult_error const& error) { ledger = {{"Disposition", "Rejected"}, {"HostDeviceMutated", false}, {"Error", winrt::to_string(error.message())}}; }
                catch (std::exception const& error) { ledger = {{"Disposition", "Rejected"}, {"HostDeviceMutated", false}, {"Error", error.what()}}; }
                co_await ui;
                output.Text(winrt::to_hstring(ledger.dump(2)));
            });
            Overview.Children().Append(check); Overview.Children().Append(AdmissionStatus);
            for (auto const& [id, device] : value.Devices) AddDevice(id, device);
        }
        void Show(winrt::Windows::UI::Xaml::Controls::StackPanel const& selected)
        {
            Overview.Visibility(selected ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
            for (auto const& row : Rows) row->Container.Visibility(!row->Removed && (!selected || row->Container == selected)
                ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        }
        VirtualPciConfiguration Read() const
        {
            VirtualPciConfiguration result; result.Configured = Enabled.IsChecked().GetBoolean();
            if (!result.Configured) return result;
            for (auto const& row : Rows)
            {
                if (row->Removed) continue;
                VirtualPciDeviceConfiguration device; device.PropagateNumaAffinity = FlagValue(row->Numa);
                for (auto const& entry : row->Rows)
                {
                    if (entry->Removed) continue;
                    auto text = winrt::to_string(entry->Function.Text());
                    if (text.empty()) throw std::invalid_argument("Enter a VirtualPci function number");
                    std::uint32_t number = 0;
                    for (auto ch : text)
                    {
                        if (ch < '0' || ch > '9' || number > (UINT16_MAX - static_cast<unsigned>(ch - '0')) / 10)
                            throw std::invalid_argument("VirtualPci function number must be 0–65535");
                        number = number * 10 + static_cast<unsigned>(ch - '0');
                    }
                    device.Functions.push_back({winrt::to_string(entry->Path.Text()), static_cast<std::uint16_t>(number), FlagValue(entry->P2P)});
                }
                if (!result.Devices.emplace(winrt::to_string(row->InstanceId.Text()), std::move(device)).second)
                    throw std::invalid_argument("Duplicate VirtualPci instance ID");
            }
            (void)ValidateVirtualPci(result); return result;
        }
    };
}
