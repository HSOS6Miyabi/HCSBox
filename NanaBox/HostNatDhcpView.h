// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostNatDhcpSettings.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Foundation.h>
#include <functional>
#include <memory>
#include <vector>
#include <string_view>
#include <array>
#include <algorithm>
#include <charconv>
#include <utility>

namespace NanaBox
{
class HostNatDhcpView : public std::enable_shared_from_this<HostNatDhcpView>
{
    using Json = nlohmann::json;
    using Panel = winrt::Windows::UI::Xaml::Controls::StackPanel;
    using Box = winrt::Windows::UI::Xaml::Controls::TextBox;
    using Choice = winrt::Windows::UI::Xaml::Controls::ComboBox;
    using Button = winrt::Windows::UI::Xaml::Controls::Button;
    using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
    Choice Networks, Prefix, Lease;
    Box Network, Gateway, PoolStart, PoolEnd, Dns;
    winrt::Windows::UI::Xaml::Controls::TextBlock Status;
    Panel Form, Actions, Details;
    winrt::Windows::UI::Xaml::Controls::TextBlock Availability;
    Json Capabilities = Json::object();
    std::vector<std::pair<Button,std::wstring>> ActionButtons;
    Json Records = Json::array();
    std::function<winrt::hstring(winrt::hstring const&, winrt::hstring const&)> Manage;
    bool Busy = false;
    std::shared_ptr<std::weak_ptr<HostNatDhcpView>> Weak = std::make_shared<std::weak_ptr<HostNatDhcpView>>();
    struct ScopeRow { Panel Container; std::vector<Box> Fields; Choice Protocol; };
    std::array<Panel,3> ScopeLists;
    std::array<std::vector<std::shared_ptr<ScopeRow>>,3> ScopeRows;
    static winrt::hstring Label(wchar_t const* en, wchar_t const* zh)
    { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? zh : en; }
    static void EnablePanel(Panel const& panel, bool enabled)
    {
        for(auto const& child:panel.Children())
        {
            if(auto control=child.try_as<winrt::Windows::UI::Xaml::Controls::Control>()) control.IsEnabled(enabled);
            else if(auto nested=child.try_as<Panel>()) EnablePanel(nested,enabled);
        }
    }
    static void Field(Panel const& panel, Box const& box, wchar_t const* en, wchar_t const* zh)
    { box.Header(winrt::box_value(Label(en,zh))); panel.Children().Append(box); }
    static void Option(Choice const& choice, wchar_t const* label, unsigned value)
    { Item item; item.Content(winrt::box_value(label)); item.Tag(winrt::box_value(value)); choice.Items().Append(item); }
    static unsigned Value(Choice const& choice)
    { return winrt::unbox_value<unsigned>(choice.SelectedItem().as<Item>().Tag()); }
    static unsigned Port(Box const& box)
    {
        auto text=winrt::to_string(box.Text());unsigned value=0;
        auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !value || value>65535)
            throw std::invalid_argument("Port must be an integer from 1 to 65535");
        return value;
    }
    bool Supported(std::wstring_view action) const
    {
        // Inventory remains readable even if probing fails or platform modules are absent.
        if(action==L"HostNatDhcpList") return true;
        auto key=winrt::to_string(winrt::hstring(action));
        return Capabilities.contains("Actions") && Capabilities.at("Actions").contains(key)
            && Capabilities.at("Actions").at(key).value("Available",false);
    }
    void UpdateAvailability()
    {
        EnablePanel(Form,!Busy && Supported(L"HostNatDhcpCreate"));
        for(auto const& entry:ActionButtons) entry.first.IsEnabled(!Busy && Supported(entry.second));
    }
    static void Detail(Panel const& panel, winrt::hstring const& text, bool heading=false)
    {
        winrt::Windows::UI::Xaml::Controls::TextBlock block;
        block.Text(text);block.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        if(heading) block.FontSize(16);
        panel.Children().Append(block);
    }
    static winrt::hstring PropertyLabel(std::string_view key)
    {
        if(key=="SwitchName") return Label(L"Switch",L"交换机");
        if(key=="Cidr") return Label(L"Subnet",L"子网");
        if(key=="NatName") return Label(L"NAT name",L"NAT 名称");
        if(key=="State") return Label(L"Reported state",L"报告状态");
        if(key=="Revision") return Label(L"Revision",L"修订号");
        if(key=="Gateway") return Label(L"Gateway",L"网关");
        if(key=="PoolStart") return Label(L"Pool start",L"地址池起点");
        if(key=="PoolEnd") return Label(L"Pool end",L"地址池终点");
        if(key=="Dns") return Label(L"DNS servers",L"DNS 服务器");
        if(key=="LeaseSeconds") return Label(L"Lease seconds",L"租约秒数");
        if(key=="Exclusions") return Label(L"Exclusions",L"排除范围");
        if(key=="Reservations") return Label(L"Reservations",L"地址保留");
        if(key=="StaticMappingID") return Label(L"Mapping ID",L"映射 ID");
        if(key=="Protocol") return Label(L"Protocol",L"协议");
        if(key=="ExternalIPAddress") return Label(L"External address",L"外部地址");
        if(key=="ExternalPort") return Label(L"External port",L"外部端口");
        if(key=="InternalIPAddress" || key=="InternalAddress") return Label(L"Internal address",L"内部地址");
        if(key=="InternalPort") return Label(L"Internal port",L"内部端口");
        return winrt::to_hstring(std::string(key));
    }
    static void Property(Panel const& panel, Json const& value, char const* key)
    { if(value.contains(key)) Detail(panel,PropertyLabel(key)+L": "+winrt::to_hstring(value.at(key).is_string()?value.at(key).get<std::string>():value.at(key).dump())); }
    void ShowRecord(Json const& record)
    {
        Details.Children().Clear();
        Detail(Details,Label(L"Saved configuration",L"已保存配置"),true);
        for(auto key:{"SwitchName","Cidr","NatName","State","Revision"})
            Property(Details,record,key);
        if(record.contains("Settings"))
        {
            auto const& settings=record.at("Settings");
            for(auto key:{"Gateway","PoolStart","PoolEnd","Dns","LeaseSeconds","Exclusions","Reservations"})
                Property(Details,settings,key);
            Detail(Details,Label(L"Requested port forwarding",L"请求的端口转发"),true);
            for(auto const& mapping:settings.value("Mappings",Json::array()))
            {
                Panel row;row.Spacing(4);
                for(auto key:{"Protocol","ExternalPort","InternalAddress","InternalPort"}) Property(row,mapping,key);
                Details.Children().Append(row);
            }
        }
    }
    void ShowInspection(Json const& result)
    {
        ShowRecord(result.at("Record"));
        Detail(Details,Label(L"Verified host network readback",L"宿主网络验真读回"),true);
        Detail(Details,Label(L"Interface index: ",L"接口索引：")+winrt::to_hstring(result.at("InterfaceIndex").dump()));
        Detail(Details,result.value("NatPresent",false)?Label(L"Owned NAT is present; identity and mapping values verified.",L"受管 NAT 存在；身份与映射值已验真。") : Label(L"Owned NAT is absent.",L"受管 NAT 不存在。"));
        Detail(Details,Label(L"Effective port forwarding readback",L"生效端口转发读回"),true);
        auto const& mappings=result.at("Mappings");
        if(mappings.empty()) Detail(Details,Label(L"No effective mappings.",L"没有生效映射。"));
        for(auto const& mapping:mappings)
        {
            Panel row;row.Spacing(4);
            for(auto key:{"StaticMappingID","Protocol","ExternalIPAddress","ExternalPort","InternalIPAddress","InternalPort"})
                Property(row,mapping,key);
            Details.Children().Append(row);
        }
    }
    void AddScopeRow(unsigned kind)
    {
        if(Busy || kind>=ScopeRows.size() || ScopeRows[kind].size()>=256) return;
        auto row=std::make_shared<ScopeRow>();row->Container.Spacing(8);
        auto field=[&](wchar_t const* en,wchar_t const* zh)
        { Box box;Field(row->Container,box,en,zh);row->Fields.push_back(box); };
        if(kind==0) { field(L"First excluded address",L"排除起始地址");field(L"Last excluded address",L"排除结束地址"); }
        else if(kind==1) { field(L"MAC address (12 hexadecimal digits)",L"MAC 地址（12 位十六进制数字）");field(L"Reserved address",L"保留地址"); }
        else
        {
            row->Protocol.Header(winrt::box_value(Label(L"Protocol",L"协议")));
            Option(row->Protocol,L"TCP",0);Option(row->Protocol,L"UDP",1);row->Protocol.SelectedIndex(0);row->Container.Children().Append(row->Protocol);
            field(L"External port",L"外部端口");field(L"Internal IPv4 address",L"内部 IPv4 地址");field(L"Internal port",L"内部端口");
        }
        Button remove;remove.Content(winrt::box_value(Label(L"Remove entry",L"移除此项")));
        remove.Click([owner=Weak,entry=std::weak_ptr<ScopeRow>(row),kind](auto const&,auto const&)
        {
            auto self=owner->lock();auto current=entry.lock();if(!self || !current || self->Busy) return;
            auto& rows=self->ScopeRows[kind];auto position=std::find(rows.begin(),rows.end(),current);
            if(position==rows.end()) return;
            uint32_t index=0;if(self->ScopeLists[kind].Children().IndexOf(current->Container,index)) self->ScopeLists[kind].Children().RemoveAt(index);
            rows.erase(position);
        });
        row->Container.Children().Append(remove);ScopeRows[kind].push_back(row);ScopeLists[kind].Children().Append(row->Container);
    }
    Json ScopeTable(unsigned kind) const
    {
        Json result=Json::array();
        for(auto const& row:ScopeRows.at(kind))
        {
            auto text=[&](size_t index){return winrt::to_string(row->Fields.at(index).Text());};
            if(kind==0) result.push_back(Json{{"Start",text(0)},{"End",text(1)}});
            else if(kind==1) result.push_back(Json{{"Mac",text(0)},{"Address",text(1)}});
            else result.push_back(Json{{"Protocol",Value(row->Protocol)==0?"TCP":"UDP"},
                {"ExternalPort",Port(row->Fields.at(0))},{"InternalAddress",text(1)},{"InternalPort",Port(row->Fields.at(2))}});
        }
        return result;
    }
    Json Selected() const
    {
        auto index = Networks.SelectedIndex();
        if (index < 0 || static_cast<size_t>(index) >= Records.size())
            throw std::invalid_argument("Select an owned network first");
        return Records.at(static_cast<size_t>(index));
    }
    Json Configuration() const
    {
        Json dns = Json::array();
        auto text = winrt::to_string(Dns.Text());
        size_t start = 0;
        while (start < text.size())
        {
            auto end = text.find(',', start); auto part = text.substr(start, end == std::string::npos ? end : end-start);
            auto first = part.find_first_not_of(" \t"); auto last = part.find_last_not_of(" \t");
            if (first == std::string::npos) throw std::invalid_argument("Empty DNS address");
            dns.push_back(part.substr(first,last-first+1));
            if (end == std::string::npos) break; start = end+1;
        }
        Json result{{"Network",winrt::to_string(Network.Text())},{"PrefixLength",Value(Prefix)},
            {"Gateway",winrt::to_string(Gateway.Text())},{"PoolStart",winrt::to_string(PoolStart.Text())},
            {"PoolEnd",winrt::to_string(PoolEnd.Text())},{"LeaseSeconds",Value(Lease)},
            {"Dns",dns},{"Exclusions",ScopeTable(0)},{"Reservations",ScopeTable(1)},{"Mappings",ScopeTable(2)}};
        (void)HostNatDhcp::Settings::Parse(result);
        return result;
    }
    struct RunResult
    {
        Json Capabilities;
        Json Result;
        Json List;
        std::string SelectedId;
        winrt::hresult Failure{0};
    };

    void ApplyRunResult(winrt::hstring const& action, RunResult& data)
    {
        auto& result = data.Result;
        auto& selectedId = data.SelectedId;
        if(action==L"HostNatDhcpList")
        {
            Capabilities=std::move(data.Capabilities);
            auto message=Capabilities.value("Available",false)
                ? Label(L"Host commands available. DHCP also requires the runtime service and explicit authorization.",L"宿主命令可用。DHCP 还需要运行时服务及明确授权。")
                : Label(L"Some host commands are unavailable. Saved configuration remains readable; unsupported actions are disabled. Missing commands: ",L"部分宿主命令不可用。仍可读取已保存配置；不支持的操作已禁用。缺少命令：");
            if(!Capabilities.value("Available",false)) message=message+winrt::to_hstring(Capabilities.value("Missing",Json::array()).dump());
            if(Capabilities.empty()) message=Label(L"Host capability discovery failed. Refresh to retry; saved configuration remains readable.",L"宿主能力探测失败。刷新可重试；仍可读取已保存配置。");
            Availability.Text(message);
        }
        auto items = data.List.at("Items"); if (!items.is_array()) throw std::invalid_argument("Invalid network inventory");
        if (action == L"HostNatDhcpCreate" && result.contains("Id")) selectedId=result.at("Id").get<std::string>();
        Records = std::move(items); Networks.Items().Clear();
        for (auto const& record : Records)
        {
            Item item;
            item.Content(winrt::box_value(winrt::to_hstring(record.value("SwitchName",std::string{}) + " · " + record.value("State",std::string{}))));
            Networks.Items().Append(item);
        }
        int selected=-1;
        for(size_t index=0; index<Records.size(); ++index)
            if(Records[index].at("Id").get<std::string>()==selectedId) selected=static_cast<int>(index);
        if(selectedId.empty() && !Records.empty()) selected=0;
        Networks.SelectedIndex(selected);
        if(selected>=0) ShowRecord(Selected()); else Details.Children().Clear();
        if(action==L"HostNatDhcpInspect") ShowInspection(result);
        std::string state=result.value("State",std::string{});
        if(result.contains("Record")) state=result.at("Record").value("State",std::string{});
        if(action==L"HostNatDhcpList")
            Status.Text(Label(L"Owned networks: ",L"受管网络：")+winrt::to_hstring(Records.size()));
        else if(result.value("Deleted",false)) Status.Text(Label(L"The stopped network was deleted.",L"已删除停止的网络。"));
        else Status.Text(Label(L"Completed. Reported state: ",L"已完成。报告状态：")+winrt::to_hstring(state.empty()?"Unknown":state));
    }

    void CompleteRun(winrt::hstring const& action, RunResult& data) noexcept
    {
        if (data.Failure.value >= 0)
        {
            try { ApplyRunResult(action, data); }
            catch (...) { data.Failure = winrt::to_hresult(); }
        }
        Busy = false;
        try
        {
            EnablePanel(Actions,true); UpdateAvailability(); Networks.IsEnabled(true);
            if (data.Failure.value < 0)
                Status.Text(Label(L"Operation failed. Inspect the owned network before retrying. Error: ",L"操作失败。请检查受管网络后重试。错误：") + winrt::to_hstring(static_cast<int32_t>(data.Failure)));
        }
        catch (...)
        {
            ::OutputDebugStringW(L"NanaBox: could not update the host NAT/DHCP controls.\n");
        }
    }

    winrt::fire_and_forget Run(winrt::hstring action, Json captured = nullptr)
    {
        if (Busy) co_return;
        auto owner = weak_from_this();
        winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
        decltype(Manage) manage;
        Json arguments;
        RunResult data;
        try
        {
            if(!Supported(action)) throw std::invalid_argument("Required host commands are unavailable");
            dispatcher = Root.Dispatcher();
            manage = Manage;
            arguments = Json::object();
            if (!captured.is_null()) arguments = std::move(captured);
            else if (action == L"HostNatDhcpCreate") arguments["Settings"] = Configuration();
            else if (action != L"HostNatDhcpList")
            { auto record = Selected(); arguments["Id"] = record.at("Id"); arguments["ExpectedRevision"] = record.at("Revision"); }
            if (arguments.contains("Id")) data.SelectedId=arguments.at("Id").get<std::string>();
            else if (Networks.SelectedIndex()>=0) data.SelectedId=Selected().at("Id").get<std::string>();
            if(action==L"HostNatDhcpList") Capabilities=Json::object();
            Busy = true; EnablePanel(Form,false); EnablePanel(Actions,false); Networks.IsEnabled(false);
            Status.Text(Label(L"Working…", L"正在处理…"));
        }
        catch (...)
        {
            data.Failure = winrt::to_hresult();
            CompleteRun(action, data);
            co_return;
        }

        try
        {
            co_await winrt::resume_background();
            if(action==L"HostNatDhcpList")
            {
                data.Capabilities = Json::object();
                try { data.Capabilities=Json::parse(winrt::to_string(manage(L"HostNatDhcpCapabilities",L"{}"))); }
                catch (...) { /* Preserve journal access when capability discovery fails. */ }
            }
            data.Result = Json::parse(winrt::to_string(manage(action,winrt::to_hstring(arguments.dump()))));
            data.List = action == L"HostNatDhcpList" ? data.Result : Json::parse(winrt::to_string(manage(L"HostNatDhcpList",L"{}")));
        }
        catch (...)
        {
            data.Failure = winrt::to_hresult();
        }

        try
        {
            // Queue delivery so the UI can finish handling any synchronous input first.
            dispatcher.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal,
                [owner, action = std::move(action), data = std::move(data)]() mutable
                {
                    if (auto view = owner.lock()) view->CompleteRun(action, data);
                });
        }
        catch (...)
        {
            // The window and its dispatcher can be closed while the host command runs.
            ::OutputDebugStringW(L"NanaBox: could not queue the host NAT/DHCP result.\n");
        }
    }
    void Action(wchar_t const* en, wchar_t const* zh, wchar_t const* action, bool confirm)
    {
        Button button;
        Panel caption; caption.Orientation(winrt::Windows::UI::Xaml::Controls::Orientation::Horizontal);caption.Spacing(8);
        winrt::Windows::UI::Xaml::Controls::FontIcon icon;
        std::wstring_view command(action);
        icon.Glyph(command==L"HostNatDhcpCreate" ? L"\xE710" : command==L"HostNatDhcpList" ? L"\xE72C" : command==L"HostNatDhcpDelete" ? L"\xE74D" : command==L"HostNatDhcpAuthorize" ? L"\xE73E" : command==L"HostNatDhcpRevoke" ? L"\xE71A" : L"\xE946");
        winrt::Windows::UI::Xaml::Controls::TextBlock captionText;captionText.Text(Label(en,zh));caption.Children().Append(icon);caption.Children().Append(captionText);button.Content(caption);
        if (confirm)
        {
            winrt::Windows::UI::Xaml::Controls::Flyout flyout; Panel content;
            winrt::Windows::UI::Xaml::Controls::TextBlock note;
            note.Text(Label(L"Apply this change to the selected owned network?", L"将此更改应用到选中的受管网络？"));
            note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            Button apply; apply.Content(winrt::box_value(Label(L"Confirm",L"确认")));
            auto captured = std::make_shared<Json>();
            flyout.Opening([weak=Weak,captured,apply,note,command=winrt::hstring(action)](auto const&,auto const&)
            {
                *captured = nullptr; apply.IsEnabled(false);
                auto self = weak->lock(); if (!self || self->Busy || !self->Supported(command)) return;
                EnablePanel(self->Form,false); self->Networks.IsEnabled(false);
                try
                {
                    if (command == L"HostNatDhcpCreate") *captured = Json{{"Settings",self->Configuration()}};
                    else { auto record = self->Selected(); *captured = Json{{"Id",record.at("Id")},{"ExpectedRevision",record.at("Revision")}}; }
                    note.Text(command == L"HostNatDhcpCreate" ? Label(L"Create a new dedicated network with the displayed configuration?",L"按当前显示的配置创建新的专用网络？") : Label(L"Apply this change to: ",L"将更改应用到：") + winrt::to_hstring(self->Selected().value("SwitchName",std::string{})) + L" (" + winrt::to_hstring(captured->at("Id").get<std::string>()) + L")");
                    apply.IsEnabled(true);
                }
                catch (...) { note.Text(command == L"HostNatDhcpCreate" ? Label(L"Complete a valid subnet, gateway, pool and DNS configuration first.",L"请先填写有效的子网、网关、地址池和 DNS。") : Label(L"Select an owned network first.",L"请先选择受管网络。")); }
            });
            flyout.Closed([owner=Weak](auto const&,auto const&)
            { if(auto self=owner->lock()) if(!self->Busy){self->UpdateAvailability();self->Networks.IsEnabled(true);} });
            apply.Click([owner=Weak,weak=winrt::make_weak(flyout),captured,command=winrt::hstring(action)](auto const&,auto const&)
            { auto self=owner->lock(); if(!self || captured->is_null()) return; if(auto popup=weak.get()) popup.Hide(); self->Run(command,*captured); });
            content.Spacing(12);content.Children().Append(note);content.Children().Append(apply);
            flyout.Content(content);button.Flyout(flyout);
        }
        else button.Click([weak=Weak,command=winrt::hstring(action)](auto const&,auto const&){if(auto self=weak->lock()) self->Run(command);});
        Actions.Children().Append(button);
        ActionButtons.emplace_back(button,action);button.IsEnabled(Supported(action));
    }
public:
    Panel Root;
    void Initialize() { *Weak = shared_from_this(); Run(L"HostNatDhcpList"); }
    explicit HostNatDhcpView(decltype(Manage) manage) : Manage(std::move(manage))
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        Root.Spacing(12);Form.Spacing(8);Actions.Spacing(8);
        TextBlock title;title.Text(Label(L"Internal network · WinNAT and DHCP",L"内部网络 · WinNAT 和 DHCP"));title.FontSize(20);
        TextBlock help;help.Text(Label(L"Creates a dedicated Internal switch. Existing NAT, Default Switch and shared networks are excluded. DHCP requires the NanaBox runtime service and explicit authorization.",L"创建专用内部交换机，不接管现有 NAT、Default Switch 或共享网络。DHCP 需要 NanaBox 运行时服务及明确授权。"));help.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        Root.Children().Append(title);Root.Children().Append(help);
        Availability.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Root.Children().Append(Availability);
        Networks.Header(winrt::box_value(Label(L"Owned networks",L"受管网络")));Root.Children().Append(Networks);
        Networks.SelectionChanged([owner=Weak](auto const&,auto const&){if(auto self=owner->lock()){if(self->Networks.SelectedIndex()>=0) self->ShowRecord(self->Selected());else self->Details.Children().Clear();}});
        Field(Form,Network,L"Network address",L"网络地址");Field(Form,Gateway,L"Host gateway address",L"宿主网关地址");
        Prefix.Header(winrt::box_value(Label(L"Subnet prefix",L"子网前缀")));for(unsigned value=8;value<=29;++value){auto label=L"/"+std::to_wstring(value);Option(Prefix,label.c_str(),value);}Prefix.SelectedIndex(16);Form.Children().Append(Prefix);
        Field(Form,PoolStart,L"DHCP pool start",L"DHCP 地址池起点");Field(Form,PoolEnd,L"DHCP pool end",L"DHCP 地址池终点");
        Field(Form,Dns,L"DNS servers (separate with commas)",L"DNS 服务器（逗号分隔）");
        Lease.Header(winrt::box_value(Label(L"Lease duration",L"租约时间")));Option(Lease,L"1 h",3600);Option(Lease,L"6 h",21600);Option(Lease,L"24 h",86400);Option(Lease,L"7 d",604800);Lease.SelectedIndex(2);Form.Children().Append(Lease);
        Panel advanced;advanced.Spacing(12);advanced.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);
        CheckBox showAdvanced;showAdvanced.Content(winrt::box_value(Label(L"Reservations, exclusions and port forwarding",L"地址保留、排除项和端口转发")));
        showAdvanced.Checked([advanced](auto const&,auto const&){advanced.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
        showAdvanced.Unchecked([advanced](auto const&,auto const&){advanced.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);});
        Form.Children().Append(showAdvanced);
        for(unsigned kind=0;kind<3;++kind)
        {
            TextBlock heading;heading.Text(kind==0?Label(L"Excluded pool ranges",L"排除的地址池范围"):kind==1?Label(L"Reserved addresses",L"保留地址"):Label(L"Static port forwarding",L"静态端口转发"));heading.FontSize(16);
            advanced.Children().Append(heading);ScopeLists[kind].Spacing(12);advanced.Children().Append(ScopeLists[kind]);
            Button add;add.Content(winrt::box_value(Label(L"Add entry",L"添加项目")));
            add.Click([owner=Weak,kind](auto const&,auto const&){if(auto self=owner->lock()) self->AddScopeRow(kind);});advanced.Children().Append(add);
        }
        Form.Children().Append(advanced);
        TextBlock createHeading;createHeading.Text(Label(L"New dedicated network",L"新建专用网络"));createHeading.FontSize(16);Root.Children().Append(createHeading);
        Root.Children().Append(Form);
        Action(L"Refresh networks",L"刷新网络",L"HostNatDhcpList",false);
        Action(L"Create dedicated network",L"创建专用网络",L"HostNatDhcpCreate",true);
        TextBlock manageHeading;manageHeading.Text(Label(L"Selected network · management",L"选中的网络 · 管理"));manageHeading.FontSize(16);Actions.Children().Append(manageHeading);
        Action(L"Inspect",L"检查",L"HostNatDhcpInspect",false);
        Action(L"Authorize DHCP",L"授权 DHCP",L"HostNatDhcpAuthorize",true);
        Action(L"Stop DHCP",L"停止 DHCP",L"HostNatDhcpRevoke",true);
        Action(L"Delete stopped network",L"删除已停止的网络",L"HostNatDhcpDelete",true);
        Root.Children().Append(Actions);Details.Spacing(8);Root.Children().Append(Details);Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Root.Children().Append(Status);
    }
};
}
