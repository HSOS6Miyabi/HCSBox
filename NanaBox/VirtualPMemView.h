// Base: f360bff016775a7577dec87219a3fe723778a087
// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPMemConfiguration.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <memory>
#include <vector>

namespace NanaBox
{
    class VirtualPMemView
    {
        using Panel = winrt::Windows::UI::Xaml::Controls::StackPanel;
        using TextBox = winrt::Windows::UI::Xaml::Controls::TextBox;
        using CheckBox = winrt::Windows::UI::Xaml::Controls::CheckBox;
        using ComboBox = winrt::Windows::UI::Xaml::Controls::ComboBox;
        using Button = winrt::Windows::UI::Xaml::Controls::Button;
        struct MappingRow { Panel Root; TextBox Offset, Path; ComboBox Format; bool Removed = false; };
        struct DeviceRow
        {
            Panel Root, Mappings; TextBox Id, Size, Path; CheckBox ReadOnly; ComboBox Format;
            std::vector<std::shared_ptr<MappingRow>> Rows; bool Removed = false;
        };
        CheckBox Enabled;
        TextBox MaximumCount, MaximumSize;
        ComboBox Backing;
        Panel DeviceList;
        std::vector<std::shared_ptr<DeviceRow>> Devices;
        bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
        wchar_t const* T(wchar_t const* en, wchar_t const* zh) const { return Chinese ? zh : en; }
        static void Name(winrt::Windows::UI::Xaml::DependencyObject const& control, wchar_t const* name)
        { winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(control, name); }
        static TextBox Text(Panel const& parent, wchar_t const* title, std::string const& initial = {})
        { TextBox box; box.Header(winrt::box_value(title)); Name(box, title); box.Text(winrt::to_hstring(initial)); parent.Children().Append(box); return box; }
        static ComboBox Choice(Panel const& parent, wchar_t const* title, std::initializer_list<wchar_t const*> values, int selected)
        {
            ComboBox box; box.Header(winrt::box_value(title)); Name(box, title);
            for (auto value : values) box.Items().Append(winrt::box_value(value));
            box.SelectedIndex(selected); parent.Children().Append(box); return box;
        }
        static std::optional<std::uint64_t> Number(TextBox const& box)
        {
            auto text = winrt::to_string(box.Text());
            if (text.empty()) return {};
            return VirtualPMemMapKey(text);
        }
        static std::uint64_t RequiredNumber(TextBox const& box)
        { auto number = Number(box); if (!number) throw std::invalid_argument("Enter a VirtualPMem device ID or mapping offset"); return *number; }
        static VirtualPMemImageFormat Format(ComboBox const& box)
        { return box.SelectedIndex() == 0 ? VirtualPMemImageFormat::Vhdx : VirtualPMemImageFormat::Vhd1; }
        void AddMapping(std::shared_ptr<DeviceRow> const& device, std::uint64_t offset, VirtualPMemMappingConfiguration const& value)
        {
            auto row = std::make_shared<MappingRow>(); row->Root.Spacing(6);
            row->Offset = Text(row->Root, T(L"Mapping byte offset", L"映射字节偏移"), std::to_string(offset));
            row->Path = Text(row->Root, T(L"Existing mapping image path", L"现有映射镜像路径"), value.HostPath);
            row->Format = Choice(row->Root, L"ImageFormat", {L"Vhdx", L"Vhd1"}, value.ImageFormat == VirtualPMemImageFormat::Vhdx ? 0 : 1);
            Button remove; remove.Content(winrt::box_value(T(L"Remove mapping", L"删除映射")));
            std::weak_ptr<MappingRow> weak = row;
            remove.Click([weak](auto const&, auto const&) { if (auto item = weak.lock()) { item->Removed = true; item->Root.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed); } });
            row->Root.Children().Append(remove); device->Mappings.Children().Append(row->Root); device->Rows.push_back(row);
        }
        void AddDevice(std::uint8_t id, VirtualPMemDeviceConfiguration const& value)
        {
            auto row = std::make_shared<DeviceRow>(); row->Root.Spacing(8);
            row->Id = Text(row->Root, T(L"Device ID (0–255)", L"设备 ID（0–255）"), std::to_string(id));
            row->Size = Text(row->Root, T(L"Size in bytes (blank: HCS default)", L"大小（字节；留空使用 HCS 默认值）"), value.SizeBytes ? std::to_string(*value.SizeBytes) : "");
            row->Path = Text(row->Root, T(L"Existing backing image path (blank for empty or mapped device)", L"现有后备镜像路径（空设备或映射设备留空）"), value.HostPath);
            row->ReadOnly.Content(winrt::box_value(T(L"Read only", L"只读"))); row->ReadOnly.IsChecked(value.ReadOnly); row->Root.Children().Append(row->ReadOnly);
            row->Format = Choice(row->Root, L"ImageFormat", {L"Vhdx", L"Vhd1"}, value.ImageFormat == VirtualPMemImageFormat::Vhdx ? 0 : 1);
            row->Root.Children().Append(row->Mappings);
            for (auto const& [offset, mapping] : value.Mappings) AddMapping(row, offset, mapping);
            Button add; add.Content(winrt::box_value(T(L"Add mapping", L"添加映射")));
            std::weak_ptr<DeviceRow> weak = row;
            add.Click([this, weak](auto const&, auto const&) { if (auto item = weak.lock()) AddMapping(item, 0, {}); });
            row->Root.Children().Append(add);
            Button remove; remove.Content(winrt::box_value(T(L"Remove device", L"删除设备")));
            remove.Click([weak](auto const&, auto const&) { if (auto item = weak.lock()) { item->Removed = true; item->Root.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed); } });
            row->Root.Children().Append(remove); DeviceList.Children().Append(row->Root); Devices.push_back(row);
        }
    public:
        Panel Root;
        explicit VirtualPMemView(VirtualPMemConfiguration const& value)
        {
            Root.Spacing(10); Enabled.Content(winrt::box_value(T(L"Configure virtual persistent memory", L"配置虚拟持久内存"))); Enabled.IsChecked(value.Configured); Root.Children().Append(Enabled);
            winrt::Windows::UI::Xaml::Controls::TextBlock note;
            note.Text(T(L"Changes apply on the next VM creation. Existing VHD/VHDX files only. Physical backing can be saved but launch is unavailable until host resource admission is implemented.", L"更改在下次创建虚拟机时生效。仅使用现有 VHD/VHDX 文件。可保存 Physical 后备配置，但宿主资源准入实现前无法启动。"));
            note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap); Root.Children().Append(note);
            MaximumCount = Text(Root, T(L"MaximumCount (0–255; blank: default)", L"MaximumCount（0–255；留空默认）"), value.MaximumCount ? std::to_string(*value.MaximumCount) : "");
            MaximumSize = Text(Root, T(L"MaximumSizeBytes (blank: default)", L"MaximumSizeBytes（留空默认）"), value.MaximumSizeBytes ? std::to_string(*value.MaximumSizeBytes) : "");
            Backing = Choice(Root, T(L"Backing", L"后备类型"), {L"HCS default", L"Virtual", L"Physical"}, value.Backing ? (*value.Backing == VirtualPMemBacking::Virtual ? 1 : 2) : 0);
            Root.Children().Append(DeviceList);
            for (auto const& [id, device] : value.Devices) AddDevice(id, device);
            Button add; add.Content(winrt::box_value(T(L"Add persistent memory device", L"添加持久内存设备")));
            add.Click([this](auto const&, auto const&)
            {
                bool used[256]{};
                for (auto const& row : Devices)
                {
                    if (row->Removed) continue;
                    try { auto id = RequiredNumber(row->Id); if (id <= UINT8_MAX) used[id] = true; }
                    catch (std::invalid_argument const&) { /* Apply reports the unfinished ID field. */ }
                }
                for (unsigned id = 0; id <= UINT8_MAX; ++id)
                    if (!used[id]) { AddDevice(static_cast<std::uint8_t>(id), {}); return; }
            }); Root.Children().Append(add);
        }
        VirtualPMemConfiguration Read() const
        {
            VirtualPMemConfiguration result;
            result.Configured = Enabled.IsChecked().Value();
            if (!result.Configured) return result;
            auto count = Number(MaximumCount);
            if (count && *count > UINT8_MAX) throw std::invalid_argument("VirtualPMem MaximumCount exceeds uint8");
            if (count) result.MaximumCount = static_cast<std::uint8_t>(*count);
            result.MaximumSizeBytes = Number(MaximumSize);
            if (Backing.SelectedIndex() > 0) result.Backing = Backing.SelectedIndex() == 1 ? VirtualPMemBacking::Virtual : VirtualPMemBacking::Physical;
            for (auto const& row : Devices)
            {
                if (row->Removed) continue;
                auto id = RequiredNumber(row->Id);
                if (id > UINT8_MAX) throw std::invalid_argument("VirtualPMem device ID exceeds uint8");
                VirtualPMemDeviceConfiguration device;
                device.HostPath = winrt::to_string(row->Path.Text()); device.SizeBytes = Number(row->Size);
                device.ReadOnly = row->ReadOnly.IsChecked().Value(); device.ImageFormat = Format(row->Format);
                for (auto const& mapping : row->Rows)
                {
                    if (mapping->Removed) continue;
                    if (!device.Mappings.emplace(RequiredNumber(mapping->Offset), VirtualPMemMappingConfiguration{winrt::to_string(mapping->Path.Text()), Format(mapping->Format)}).second)
                        throw std::invalid_argument("Duplicate VirtualPMem mapping offset");
                }
                if (!result.Devices.emplace(static_cast<std::uint8_t>(id), std::move(device)).second)
                    throw std::invalid_argument("Duplicate VirtualPMem device ID");
            }
            (void)ValidateVirtualPMem(result); return result;
        }
    };
}
