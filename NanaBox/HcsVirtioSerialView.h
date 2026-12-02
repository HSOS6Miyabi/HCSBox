// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsVirtioSerial.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
    class HcsVirtioSerialView
    {
        using Panel = winrt::Windows::UI::Xaml::Controls::StackPanel;
        using TextBox = winrt::Windows::UI::Xaml::Controls::TextBox;
        using Button = winrt::Windows::UI::Xaml::Controls::Button;
        static winrt::hstring Text(wchar_t const* en, wchar_t const* zh)
        { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? zh : en; }
        static void Id(winrt::Windows::UI::Xaml::FrameworkElement const& control, winrt::hstring const& id)
        { winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(control, id); }
        Panel m_List;
        Button m_Add;
        std::uint64_t m_NextRowId = 0;
        bool m_Loading = false;
        void Changed() { if (!m_Loading && OnChanged) OnChanged(); }
    public:
        struct Row
        {
            Panel Container;
            TextBox PortId, Name, NamedPipe, Description;
        };
        Panel Root;
        std::vector<Row> Rows;
        std::function<void()> OnChanged;

        HcsVirtioSerialView()
        {
            using namespace winrt::Windows::UI::Xaml::Controls;
            TextBlock heading; heading.Text(Text(L"Virtio serial channels", L"Virtio 串行通道")); heading.FontSize(20);
            TextBlock help; help.Text(Text(
                L"Channels are created with the virtual machine. A compatible guest Virtio serial driver is required. The guest name is separate from the host named pipe. Changes take effect after a full shutdown and next start.",
                L"通道随虚拟机创建，需要兼容的来宾 Virtio 串口驱动。来宾通道名称与主机命名管道不同。修改在完全关闭并再次启动后生效。"));
            help.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            m_Add.Content(winrt::box_value(Text(L"Add channel", L"添加通道"))); Id(m_Add,L"VirtioSerialAdd");
            m_Add.Click([this](auto const&, auto const&)
            {
                if (Rows.size() >= 256) return;
                // Find the first unused ID without parsing unsaved editor input.
                std::set<std::wstring> used;
                for (auto const& row : Rows) used.emplace(row.PortId.Text().c_str());
                std::uint32_t next = 0; while (used.count(std::to_wstring(next))) ++next;
                VirtioSerialPortConfiguration port; port.PortId = next;
                GUID guid{}; winrt::check_hresult(::CoCreateGuid(&guid));
                port.NamedPipe = "\\\\.\\pipe\\NanaBox.VirtioSerial." + winrt::to_string(winrt::to_hstring(winrt::guid(guid)));
                Add(port); Changed();
            });
            Root.Children().Append(heading); Root.Children().Append(help); Root.Children().Append(m_Add); Root.Children().Append(m_List);
        }

        void Add(VirtioSerialPortConfiguration const& value)
        {
            Row row;
            row.Container.Spacing(8);
            auto suffix = winrt::to_hstring(m_NextRowId++);
            auto field = [&](TextBox const& box, wchar_t const* en, wchar_t const* zh, wchar_t const* name, std::string const& text)
            {
                box.Header(winrt::box_value(Text(en,zh))); box.Text(winrt::to_hstring(text));
                Id(box,winrt::hstring(name)+suffix); row.Container.Children().Append(box);
                box.TextChanged([this](auto const&, auto const&) { Changed(); });
            };
            field(row.PortId,L"Port ID (0–4294967295)",L"端口 ID（0–4294967295）",L"VirtioSerialPortId",std::to_string(value.PortId));
            field(row.Name,L"Guest channel name (optional)",L"来宾通道名称（可选）",L"VirtioSerialName",value.Name);
            field(row.NamedPipe,L"Host named pipe",L"主机命名管道",L"VirtioSerialPipe",value.NamedPipe);
            field(row.Description,L"Description (optional)",L"说明（可选）",L"VirtioSerialDescription",value.Description);
            row.Description.AcceptsReturn(true); row.Description.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            Button remove; remove.Content(winrt::box_value(Text(L"Remove channel",L"移除通道"))); Id(remove,L"VirtioSerialRemove"+suffix);
            auto container = row.Container;
            remove.Click([this,weakContainer=winrt::make_weak(container)](auto const&, auto const&)
            {
                auto container = weakContainer.get(); if (!container) return;
                auto found = std::find_if(Rows.begin(),Rows.end(),[&](auto const& item) { return item.Container == container; });
                if (found == Rows.end()) return;
                std::uint32_t index = 0; if (m_List.Children().IndexOf(container,index)) m_List.Children().RemoveAt(index);
                Rows.erase(found); m_Add.IsEnabled(Rows.size() < 256); Changed();
            });
            row.Container.Children().Append(remove); m_List.Children().Append(row.Container); Rows.push_back(row);
            m_Add.IsEnabled(Rows.size() < 256);
        }

        void Load(std::vector<VirtioSerialPortConfiguration> const& ports)
        {
            ValidateVirtioSerialPorts(ports); m_Loading = true;
            m_List.Children().Clear(); Rows.clear(); for (auto const& port : ports) Add(port);
            m_Loading = false;
        }

        std::vector<VirtioSerialPortConfiguration> Read() const
        {
            std::vector<VirtioSerialPortConfiguration> result;
            for (auto const& row : Rows)
            {
                auto text = winrt::to_string(row.PortId.Text());
                if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != std::string::npos)
                    throw std::invalid_argument("Virtio serial port ID must be an unsigned decimal integer");
                auto id = std::stoull(text);
                if (id > UINT32_MAX) throw std::invalid_argument("Virtio serial port ID exceeds uint32");
                result.push_back({static_cast<std::uint32_t>(id),winrt::to_string(row.Name.Text()),
                    winrt::to_string(row.NamedPipe.Text()),winrt::to_string(row.Description.Text())});
            }
            ValidateVirtioSerialPorts(result); return result;
        }
    };
}
