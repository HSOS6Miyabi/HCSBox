// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostDhcpLeaseEvidence.h"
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
    Choice Networks, Prefix, Lease, ExistingSwitch, ExistingNat;
    Box Name, Network, Gateway, PoolStart, PoolEnd, Dns;
    winrt::Windows::UI::Xaml::Controls::CheckBox EnableNat, EnableDhcp;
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
    static std::string Identifier(Choice const& choice)
    { return choice.SelectedIndex()<0 ? std::string{} : winrt::to_string(winrt::unbox_value<winrt::hstring>(choice.SelectedItem().as<Item>().Tag())); }
    static void NamedOption(Choice const& choice, std::string const& name, std::string const& id)
    { Item item;item.Content(winrt::box_value(winrt::to_hstring(name)));item.Tag(winrt::box_value(winrt::to_hstring(id)));choice.Items().Append(item); }
    Json CreationConfiguration() const
    {
        Json result{{"Settings",Configuration()}};
        auto id=Identifier(ExistingSwitch);if(id.empty())result["Name"]=winrt::to_string(Name.Text());else result["SwitchId"]=id;
        return result;
    }
    static unsigned Value(Choice const& choice)
    { return winrt::unbox_value<unsigned>(choice.SelectedItem().as<Item>().Tag()); }
    static std::string NormalizeMac(std::string value)
    {
        value.erase(std::remove_if(value.begin(),value.end(),[](char c){return c==':'||c=='-'||c==' ';}),value.end());
        std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return c>='A'&&c<='F'?char(c-'A'+'a'):char(c);});
        return value;
    }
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
        EnablePanel(Form,!Busy && (Supported(L"HostNatDhcpCreate") || Supported(L"HostNatDhcpUpdate")));
        ExistingSwitch.IsEnabled(!Busy && Networks.SelectedIndex()<0);
        Name.IsEnabled(!Busy && Networks.SelectedIndex()<0 && ExistingSwitch.SelectedIndex()==0);
        Network.IsEnabled(!Busy && Networks.SelectedIndex()<0 && Supported(L"HostNatDhcpCreate"));
        Gateway.IsEnabled(Network.IsEnabled());Prefix.IsEnabled(Network.IsEnabled());
        EnablePanel(ScopeLists[2],!Busy && Identifier(ExistingNat).empty());
        for(auto const& entry:ActionButtons) entry.first.IsEnabled(!Busy && Supported(entry.second)
            && (entry.second==L"HostNatDhcpCreate" ? Networks.SelectedIndex()<0 : entry.second==L"HostNatDhcpList" || Networks.SelectedIndex()>=0));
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
        if(key=="EnableNat") return Label(L"NAT enabled",L"启用 NAT");
        if(key=="EnableDhcp") return Label(L"DHCP enabled",L"启用 DHCP");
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
        if(record.contains("DhcpLeaseStartup"))
        {
            auto startup=NanaBox::HostNatDhcp::LeaseEvidence::ReadStartupReport(record);
            if(!startup)
                Detail(Details,Label(L"DHCP lease startup evidence is unavailable or does not match this record.",
                    L"DHCP 租约启动证据不可用，或与当前记录不匹配。"));
            else
            {
                Detail(Details,Label(L"Last verified DHCP lease startup (not a live lease list)",L"上次已验真的 DHCP 租约启动结果（不是当前租约列表）"),true);
                Detail(Details,startup->Restored
                    ? Label(L"Reconciled the existing protected lease file.",L"已核对现有的受保护租约文件。")
                    : Label(L"No prior lease file was found at startup.",L"启动时未找到旧租约文件。"));
                Detail(Details,Label(L"Retained: ",L"保留：")+winrt::to_hstring(startup->Retained));
                Detail(Details,Label(L"Expired and removed: ",L"过期并移除：")+winrt::to_hstring(startup->Expired));
                Detail(Details,Label(L"Quarantined (included in retained): ",L"隔离（计入保留）：")+winrt::to_hstring(startup->Quarantined));
            }
        }
        if(record.contains("Settings"))
        {
            auto const& settings=record.at("Settings");
            for(auto key:{"EnableNat","EnableDhcp","Gateway","PoolStart","PoolEnd","Dns","LeaseSeconds","Exclusions","Reservations"})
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
    void LoadRecord(Json const& record)
    {
        auto const& settings=record.at("Settings");
        Name.Text(winrt::to_hstring(record.value("Name",record.value("SwitchName",std::string{}))));
        auto load=[&](Box const& box,char const* key){box.Text(winrt::to_hstring(settings.at(key).get<std::string>()));};
        load(Network,"Network");load(Gateway,"Gateway");load(PoolStart,"PoolStart");load(PoolEnd,"PoolEnd");
        auto select=[](Choice const& choice,unsigned value)
        {
            for(uint32_t i=0;i<choice.Items().Size();++i)
                if(winrt::unbox_value<unsigned>(choice.Items().GetAt(i).as<Item>().Tag())==value) {choice.SelectedIndex(i);return;}
            auto label=std::to_wstring(value);Option(choice,label.c_str(),value);choice.SelectedIndex(choice.Items().Size()-1);
        };
        select(Prefix,settings.at("PrefixLength").get<unsigned>());select(Lease,settings.at("LeaseSeconds").get<unsigned>());
        std::string dns;for(auto const& address:settings.at("Dns")){if(!dns.empty())dns+=", ";dns+=address.get<std::string>();}Dns.Text(winrt::to_hstring(dns));
        auto nat=settings.value("ExistingNatName",std::string{});ExistingNat.SelectedIndex(0);
        bool found=nat.empty();for(uint32_t i=1;i<ExistingNat.Items().Size();++i){ExistingNat.SelectedIndex(i);if(Identifier(ExistingNat)==nat){found=true;break;}}
        if(!found){NamedOption(ExistingNat,nat,nat);ExistingNat.SelectedIndex(ExistingNat.Items().Size()-1);}else if(nat.empty())ExistingNat.SelectedIndex(0);
        EnableNat.IsChecked(settings.value("EnableNat",true));EnableDhcp.IsChecked(settings.value("EnableDhcp",true));
        for(unsigned kind=0;kind<3;++kind)
        {
            ScopeLists[kind].Children().Clear();ScopeRows[kind].clear();
            auto key=kind==0?"Exclusions":kind==1?"Reservations":"Mappings";
            for(auto const& value:settings.value(key,Json::array()))
            {
                // Inventory delivery occurs while Busy; loading saved rows is not an edit.
                bool busy=Busy;Busy=false;auto count=ScopeRows[kind].size();AddScopeRow(kind);Busy=busy;
                if(ScopeRows[kind].size()==count)throw std::invalid_argument("Unsupported saved scope row");
                auto const& row=ScopeRows[kind].back();
                if(kind==0){row->Fields[0].Text(winrt::to_hstring(value.at("Start").get<std::string>()));row->Fields[1].Text(winrt::to_hstring(value.at("End").get<std::string>()));}
                else if(kind==1){row->Fields[0].Text(winrt::to_hstring(value.at("Mac").get<std::string>()));row->Fields[1].Text(winrt::to_hstring(value.at("Address").get<std::string>()));}
                else {row->Protocol.SelectedIndex(value.at("Protocol")=="TCP"?0:1);row->Fields[0].Text(winrt::to_hstring(value.at("ExternalPort").get<unsigned>()));row->Fields[1].Text(winrt::to_hstring(value.at("InternalAddress").get<std::string>()));row->Fields[2].Text(winrt::to_hstring(value.at("InternalPort").get<unsigned>()));}
            }
        }
        ShowRecord(record);UpdateAvailability();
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
        if(Busy || kind>=ScopeRows.size() || ScopeRows[kind].size()>=256 || (kind==2 && !Identifier(ExistingNat).empty())) return;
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
        result["EnableNat"]=EnableNat.IsChecked().Value();
        result["EnableDhcp"]=EnableDhcp.IsChecked().Value();
        auto existingNat=Identifier(ExistingNat);if(!existingNat.empty())result["ExistingNatName"]=existingNat;
        (void)HostNatDhcp::Settings::Parse(result);
        return result;
    }
    struct RunResult
    {
        Json Capabilities;
        Json Candidates=Json::object();
        Json Result;
        Json List;
        std::string SelectedId;
        std::function<void(winrt::hstring)> Completion;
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
                ? Label(L"Host commands available. Saving DHCP settings also starts or stops DHCP through the runtime service.",L"宿主命令可用。保存 DHCP 设置时会通过运行时服务启动或停止 DHCP。")
                : Label(L"Some host commands are unavailable. Saved configuration remains readable; unsupported actions are disabled. Missing commands: ",L"部分宿主命令不可用。仍可读取已保存配置；不支持的操作已禁用。缺少命令：");
            if(!Capabilities.value("Available",false)) message=message+winrt::to_hstring(Capabilities.value("Missing",Json::array()).dump());
            if(Capabilities.empty()) message=Label(L"Host capability discovery failed. Refresh to retry; saved configuration remains readable.",L"宿主能力探测失败。刷新可重试；仍可读取已保存配置。");
            Availability.Text(message);
            auto switchId=Identifier(ExistingSwitch),natName=Identifier(ExistingNat);
            ExistingSwitch.Items().Clear();ExistingNat.Items().Clear();
            NamedOption(ExistingSwitch,winrt::to_string(Label(L"Create a new dedicated Internal switch",L"创建新的专用内部交换机")),"");
            NamedOption(ExistingNat,winrt::to_string(Label(L"Create NanaBox-managed NAT",L"创建 NanaBox 受管 NAT")),"");
            for(auto const& value:data.Candidates.value("Switches",Json::array()))NamedOption(ExistingSwitch,value.at("Name").get<std::string>(),value.at("Id").get<std::string>());
            for(auto const& value:data.Candidates.value("Nats",Json::array()))NamedOption(ExistingNat,value.at("Name").get<std::string>()+" · "+value.value("InternalIPInterfaceAddressPrefix",std::string{}),value.at("Name").get<std::string>());
            ExistingSwitch.SelectedIndex(0);ExistingNat.SelectedIndex(0);
            for(uint32_t i=0;i<ExistingSwitch.Items().Size();++i){ExistingSwitch.SelectedIndex(i);if(Identifier(ExistingSwitch)==switchId)break;ExistingSwitch.SelectedIndex(0);}
            for(uint32_t i=0;i<ExistingNat.Items().Size();++i){ExistingNat.SelectedIndex(i);if(Identifier(ExistingNat)==natName)break;ExistingNat.SelectedIndex(0);}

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
        if(selected>=0) LoadRecord(Selected()); else Details.Children().Clear();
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
        try {if(data.Completion)data.Completion(Status.Text());}catch(...){}

    }

    winrt::fire_and_forget Run(winrt::hstring action, Json captured = nullptr, std::function<void(winrt::hstring)> completion = {})
    {
        if (Busy) co_return;
        auto owner = weak_from_this();
        winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
        decltype(Manage) manage;
        Json arguments;
        RunResult data;
        data.Completion=std::move(completion);
        try
        {
            if(!Supported(action)) throw std::invalid_argument("Required host commands are unavailable");
            dispatcher = Root.Dispatcher();
            manage = Manage;
            arguments = Json::object();
            if (!captured.is_null()) arguments = std::move(captured);
            else if (action == L"HostNatDhcpCreate") arguments=CreationConfiguration();
            else if (action == L"HostNatDhcpUpdate") {auto record=Selected();arguments=Json{{"Id",record.at("Id")},{"ExpectedRevision",record.at("Revision")},{"Settings",Configuration()}};}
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
                try {data.Candidates=Json::parse(winrt::to_string(manage(L"HostNatDhcpCandidates",L"{}")));}catch(...){}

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
        icon.Glyph(command==L"HostNatDhcpCreate" ? L"\xE710" : command==L"HostNatDhcpList" ? L"\xE72C" : command==L"HostNatDhcpDelete" ? L"\xE74D" : command==L"HostNatDhcpUpdate" ? L"\xE73E" : command==L"HostNatDhcpRevoke" ? L"\xE71A" : L"\xE946");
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
                    if (command == L"HostNatDhcpCreate") *captured = self->CreationConfiguration();
                    else if(command == L"HostNatDhcpUpdate") {auto record=self->Selected();*captured=Json{{"Id",record.at("Id")},{"ExpectedRevision",record.at("Revision")},{"Settings",self->Configuration()}};}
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
    void AddInterfaceReservationEditor(Panel const& panel, std::function<std::string()> mac)
    {
        Choice switches;switches.Header(winrt::box_value(Label(L"Managed switch for DHCP reservation",L"DHCP 地址保留所属受管交换机")));
        Box address;Field(panel,address,L"Reserved IPv4 address (leave blank to remove)",L"保留 IPv4 地址（留空以移除）");
        panel.Children().Append(switches);
        auto fill=[owner=Weak,switches]()
        {
            if(auto self=owner->lock()) {switches.Items().Clear();for(auto const& record:self->Records)try{Item item;item.Content(winrt::box_value(winrt::to_hstring(record.value("SwitchName",std::string{})+(record.at("Settings").value("EnableDhcp",true)?"":" [DHCP disabled]"))));item.Tag(winrt::box_value(winrt::to_hstring(record.at("Id").get<std::string>())));switches.Items().Append(item);}catch(...){}}
        };
        fill();Button refresh;refresh.Content(winrt::box_value(Label(L"Reload switch choices",L"重新载入交换机选项")));refresh.Click([fill](auto const&,auto const&){fill();});panel.Children().Append(refresh);
        winrt::Windows::UI::Xaml::Controls::TextBlock note;note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);panel.Children().Append(note);
        switches.SelectionChanged([owner=Weak,switches,address,mac,note](auto const&,auto const&)
        {
            try
            {
                auto self=owner->lock();if(!self || switches.SelectedIndex()<0)return;
                auto id=winrt::to_string(winrt::unbox_value<winrt::hstring>(switches.SelectedItem().as<Item>().Tag()));
                address.Text(L"");for(auto const& record:self->Records)if(record.at("Id")==id)
                {
                    note.Text(record.at("Settings").value("EnableDhcp",true)?Label(L"Verify that this interface is attached to the selected switch. Blank address removes its reservation.",L"请确认此接口连接到所选交换机。地址留空可移除保留。") : Label(L"DHCP is disabled on this switch. Saved reservations take effect when switch DHCP is enabled.",L"此交换机已禁用 DHCP。地址保留将在启用交换机 DHCP 后生效。"));
                    for(auto const& item:record.at("Settings").value("Reservations",Json::array()))if(NormalizeMac(item.at("Mac").get<std::string>())==NormalizeMac(mac()))address.Text(winrt::to_hstring(item.at("Address").get<std::string>()));
                }
            }
            catch(...){note.Text(Label(L"Cannot read this reservation. Reload switch choices and retry.",L"无法读取此地址保留。请重新载入交换机选项后重试。"));}
        });
        Button save;save.Content(winrt::box_value(Label(L"Save interface DHCP reservation",L"保存接口 DHCP 地址保留")));
        save.Click([owner=Weak,switches,address,mac,note](auto const&,auto const&)
        {
            auto self=owner->lock();if(!self)return;if(self->Busy){note.Text(Label(L"Another switch operation is running. Retry when it finishes.",L"另一交换机操作正在运行，请完成后重试。"));return;}
            try
            {
                if(switches.SelectedIndex()<0)throw std::invalid_argument("Select the interface's managed switch");
                auto id=winrt::to_string(winrt::unbox_value<winrt::hstring>(switches.SelectedItem().as<Item>().Tag()));
                auto record=std::find_if(self->Records.begin(),self->Records.end(),[&](auto const& value){return value.at("Id")==id;});
                if(record==self->Records.end())throw std::invalid_argument("Refresh switch choices");
                auto settings=record->at("Settings");auto value=NormalizeMac(mac());
                if(value.size()!=12 || !std::all_of(value.begin(),value.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}) || value=="000000000000" || (std::stoi(value.substr(0,2),nullptr,16)&1))throw std::invalid_argument("Set a static unicast MAC");
                auto reservations=Json::array();for(auto const& item:settings.value("Reservations",Json::array()))if(NormalizeMac(item.at("Mac").get<std::string>())!=value)reservations.push_back(item);
                auto reserved=winrt::to_string(address.Text());if(!reserved.empty())reservations.push_back(Json{{"Mac",value},{"Address",reserved}});settings["Reservations"]=reservations;
                (void)HostNatDhcp::Settings::Parse(settings);
                note.Text(Label(L"Saving reservation…",L"正在保存地址保留…"));
                self->Run(L"HostNatDhcpUpdate",Json{{"Id",id},{"ExpectedRevision",record->at("Revision")},{"Settings",settings}},[weakNote=winrt::make_weak(note)](winrt::hstring message){if(auto current=weakNote.get())current.Text(message);});
            }
            catch(...){note.Text(Label(L"Choose the correct switch, a static unicast MAC and a valid reserved IPv4 address. Check switch settings for availability.",L"请选择正确交换机，并填写固定单播 MAC 和有效保留 IPv4 地址。可在交换机设置中查看可用状态。"));}
        });panel.Children().Append(save);
    }
    void PrepareReservation(std::string mac)
    {
        if(Busy)return;
        mac=NormalizeMac(std::move(mac));
        if(mac.size()!=12 || !std::all_of(mac.begin(),mac.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}))
        {Status.Text(Label(L"Set a static interface MAC before adding a DHCP reservation.",L"添加 DHCP 地址保留前请先设置固定接口 MAC。"));return;}
        for(size_t i=0;i<Records.size();++i)
            for(auto const& reservation:Records[i].at("Settings").value("Reservations",Json::array()))
                if(NormalizeMac(reservation.at("Mac").get<std::string>())==mac) {Networks.SelectedIndex(static_cast<int>(i));LoadRecord(Selected());return;}
        if(Networks.SelectedIndex()<0)
        {Status.Text(Label(L"Select the interface's managed switch, then open reservations again.",L"请选择接口连接的受管交换机，然后再次打开地址保留。"));return;}
        if(ScopeRows[1].size()>=256){Status.Text(Label(L"The switch reservation limit has been reached.",L"此交换机的地址保留数量已达上限。"));return;}
        AddScopeRow(1);ScopeRows[1].back()->Fields[0].Text(winrt::to_hstring(mac));
        Status.Text(Label(L"Reservation draft added for this MAC. Verify the selected switch, enter its reserved address, then save switch settings.",L"已为此 MAC 添加地址保留草稿。请核对选中交换机，填写保留地址，再保存交换机设置。"));
    }
    void Initialize() { *Weak = shared_from_this(); Run(L"HostNatDhcpList"); }
    explicit HostNatDhcpView(decltype(Manage) manage) : Manage(std::move(manage))
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        Root.Spacing(12);Form.Spacing(8);Actions.Spacing(8);
        TextBlock title;title.Text(Label(L"Switch settings · NAT and DHCP",L"交换机设置 · NAT 和 DHCP"));title.FontSize(20);
        TextBlock help;help.Text(Label(L"Creates a dedicated Internal switch. Existing NAT, Default Switch and shared networks are excluded. NAT, DHCP, reservations and forwarding apply to the entire selected switch. Saving applies DHCP automatically.",L"创建专用内部交换机，不接管现有 NAT、Default Switch 或共享网络。NAT、DHCP、地址保留和转发适用于整个选中交换机；保存时会自动应用 DHCP。"));help.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        Root.Children().Append(title);Root.Children().Append(help);
        Availability.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Root.Children().Append(Availability);
        Networks.Header(winrt::box_value(Label(L"Managed switches",L"受管交换机")));Root.Children().Append(Networks);
        Networks.SelectionChanged([owner=Weak](auto const&,auto const&){if(auto self=owner->lock()){try{if(self->Networks.SelectedIndex()>=0) self->LoadRecord(self->Selected());else self->Details.Children().Clear();self->UpdateAvailability();}catch(...){self->Status.Text(Label(L"Cannot load this switch configuration. Refresh and retry.",L"无法载入此交换机配置，请刷新后重试。"));}}});
        ExistingSwitch.Header(winrt::box_value(Label(L"Switch to configure",L"要配置的交换机")));NamedOption(ExistingSwitch,winrt::to_string(Label(L"Create a new dedicated Internal switch",L"创建新的专用内部交换机")),"");ExistingSwitch.SelectedIndex(0);Form.Children().Append(ExistingSwitch);
        ExistingSwitch.SelectionChanged([owner=Weak](auto const&,auto const&){if(auto self=owner->lock())try{self->UpdateAvailability();}catch(...){}});
        Field(Form,Name,L"New switch name",L"新交换机名称");
        ExistingNat.Header(winrt::box_value(Label(L"NAT association",L"NAT 关联")));NamedOption(ExistingNat,winrt::to_string(Label(L"Create NanaBox-managed NAT",L"创建 NanaBox 受管 NAT")),"");ExistingNat.SelectedIndex(0);Form.Children().Append(ExistingNat);
        ExistingNat.SelectionChanged([owner=Weak](auto const&,auto const&){if(auto self=owner->lock())try{self->UpdateAvailability();}catch(...){}});
        Detail(Form,Label(L"Existing Internal switches must already have the exact gateway and subnet configured. An existing NAT association is read-only: mappings cannot be edited, and disabling NAT only detaches this association; the shared NAT remains active.",L"现有内部交换机必须已配置完全一致的网关和子网。已有 NAT 关联为只读：不能编辑其端口映射，禁用 NAT 仅解除关联，共享 NAT 仍继续运行。"));
        EnableNat.Content(winrt::box_value(Label(L"Enable NAT for this switch",L"为此交换机启用 NAT")));EnableNat.IsChecked(true);Form.Children().Append(EnableNat);
        EnableDhcp.Content(winrt::box_value(Label(L"Enable DHCP server for this switch",L"为此交换机启用 DHCP 服务器")));EnableDhcp.IsChecked(true);Form.Children().Append(EnableDhcp);
        Field(Form,Network,L"Network address",L"网络地址");Field(Form,Gateway,L"Host gateway address",L"宿主网关地址");
        Prefix.Header(winrt::box_value(Label(L"Subnet prefix",L"子网前缀")));for(unsigned value=8;value<=29;++value){auto label=L"/"+std::to_wstring(value);Option(Prefix,label.c_str(),value);}Prefix.SelectedIndex(16);Form.Children().Append(Prefix);
        Field(Form,PoolStart,L"DHCP pool start",L"DHCP 地址池起点");Field(Form,PoolEnd,L"DHCP pool end",L"DHCP 地址池终点");
        Field(Form,Dns,L"DNS servers (separate with commas)",L"DNS 服务器（逗号分隔）");
        Lease.Header(winrt::box_value(Label(L"Lease duration",L"租约时间")));Option(Lease,L"1 h",3600);Option(Lease,L"6 h",21600);Option(Lease,L"24 h",86400);Option(Lease,L"7 d",604800);Lease.SelectedIndex(2);Form.Children().Append(Lease);
        Panel advanced;advanced.Spacing(12);
        for(unsigned kind=0;kind<3;++kind)
        {
            TextBlock heading;heading.Text(kind==0?Label(L"Excluded pool ranges",L"排除的地址池范围"):kind==1?Label(L"Reserved addresses",L"保留地址"):Label(L"Static port forwarding",L"静态端口转发"));heading.FontSize(16);
            advanced.Children().Append(heading);ScopeLists[kind].Spacing(12);advanced.Children().Append(ScopeLists[kind]);
            Button add;add.Content(winrt::box_value(Label(L"Add entry",L"添加项目")));
            add.Click([owner=Weak,kind](auto const&,auto const&){if(auto self=owner->lock()) self->AddScopeRow(kind);});advanced.Children().Append(add);
        }
        Form.Children().Append(advanced);
        TextBlock createHeading;createHeading.Text(Label(L"Switch configuration",L"交换机配置"));createHeading.FontSize(16);Root.Children().Append(createHeading);
        Root.Children().Append(Form);
        Detail(Root,Label(L"Subnet, prefix and host gateway are fixed after creation. Recreate the switch to change them. DHCP reservations require a stable interface MAC and a guest using DHCP.",L"交换机创建后不能更改子网、前缀和宿主网关；更改这些设置需重新创建交换机。DHCP 地址保留需要稳定的接口 MAC，且客户机使用 DHCP。"));
        Action(L"Refresh networks",L"刷新网络",L"HostNatDhcpList",false);
        Button newSwitch;newSwitch.Content(winrt::box_value(Label(L"New switch",L"新建交换机")));
        newSwitch.Click([owner=Weak](auto const&,auto const&){if(auto self=owner->lock()){if(self->Busy)return;self->Networks.SelectedIndex(-1);self->Name.Text(L"");self->UpdateAvailability();}});Actions.Children().Append(newSwitch);
        Action(L"Create dedicated switch",L"创建专用交换机",L"HostNatDhcpCreate",true);
        TextBlock manageHeading;manageHeading.Text(Label(L"Selected network · management",L"选中的网络 · 管理"));manageHeading.FontSize(16);Actions.Children().Append(manageHeading);
        Action(L"Inspect",L"检查",L"HostNatDhcpInspect",false);
        Action(L"Save selected switch settings",L"保存选中交换机设置",L"HostNatDhcpUpdate",true);
        Action(L"Delete stopped network",L"删除已停止的网络",L"HostNatDhcpDelete",true);
        Root.Children().Append(Actions);Details.Spacing(8);Root.Children().Append(Details);Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);Root.Children().Append(Status);
    }
};
}
