// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "MirroredNetworking.h"
#include "RuntimeControlProtocol.h"
#include "RuntimeService.h"
#include "Utils.h"
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
using GuestIPv4Execute=std::function<nlohmann::json(std::string const&,nlohmann::json const&)>;

// Resolve the selected registration through the runtime service and retain the
// authenticated instance from the first explicit query. Configuration RuntimeId
// fields never identify a live guest.
inline GuestIPv4Execute CreateGuestIPv4Operations(std::wstring path,
    std::function<nlohmann::json(nlohmann::json const&)> service=ExecuteRuntimeServiceAction)
{
    struct Binding
    {
        std::wstring Path;
        std::string Id;
        nlohmann::json Instance=nullptr;
        std::mutex Gate;
        std::function<nlohmann::json(nlohmann::json const&)> Service;
        nlohmann::json Execute(std::string const& action,nlohmann::json const& settings)
        {
            std::lock_guard lock(Gate);
            auto catalog=Service({{"Action","List"}});
            std::string selected;unsigned matches=0;
            for(auto const& entry:catalog.at("Machines"))
                if(!::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(entry.at("SourcePath").get<std::string>()).c_str()).c_str(),Path.c_str()))
                {selected=CanonicalNativeCheckpointId(entry.at("Id").get<std::string>());++matches;}
            if(matches!=1||(!Id.empty()&&Id!=selected))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The guest registration changed; reopen settings.");
            Id=selected;
            auto status=Service({{"Action","GuestRuntimeStatus"},{"Id",Id}});
            auto current=status.at("Instance");
            if(Instance.is_null())Instance=current;
            else RuntimeControlDetail::RequireInstance(Instance,current);
            return Service({{"Action","GuestNetworkIPv4"},{"Id",Id},{"ExpectedInstance",Instance},
                {"Request",{{"Action",action},{"Settings",settings}}}});
        }
    };
    auto binding=std::make_shared<Binding>();
    binding->Path=::GetAbsolutePath(path.c_str());binding->Service=std::move(service);
    return [binding](std::string const& action,nlohmann::json const& settings){return binding->Execute(action,settings);};
}

class GuestIPv4View:public std::enable_shared_from_this<GuestIPv4View>
{
    using Json=nlohmann::json;
    using StackPanel=winrt::Windows::UI::Xaml::Controls::StackPanel;
    using TextBlock=winrt::Windows::UI::Xaml::Controls::TextBlock;
    using TextBox=winrt::Windows::UI::Xaml::Controls::TextBox;
    using Button=winrt::Windows::UI::Xaml::Controls::Button;
    using ComboBox=winrt::Windows::UI::Xaml::Controls::ComboBox;
    using ComboBoxItem=winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
    using CheckBox=winrt::Windows::UI::Xaml::Controls::CheckBox;
    StackPanel Panel;
    TextBlock Status,Current,Limit;
    TextBox TargetMac,Address,Prefix,Gateway,Dns;
    Button Query,Apply;
    ComboBox Mode;
    ComboBoxItem StaticItem,DhcpItem;
    CheckBox Acknowledge;
    std::function<std::string()> Mac;
    GuestIPv4Execute Execute;
    Json Capabilities=Json::object();
    std::string QueriedMac;
    std::uint64_t Revision=0;
    bool Busy=false,Closed=false,Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
    winrt::hstring Text(wchar_t const* en,wchar_t const* zh) const{return Chinese?zh:en;}
    static std::string CanonicalMac(std::string const& text)
    {
        std::string result;
        for(auto c:text)
        {
            if(c==':'||c=='-')continue;
            if(c>='A'&&c<='F')c=char(c-'A'+'a');
            if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))throw winrt::hresult_invalid_argument(L"Invalid adapter MAC address.");
            result+=c;
        }
        if(result.size()!=12||result=="000000000000"||(std::stoi(result.substr(0,2),nullptr,16)&1))
            throw winrt::hresult_invalid_argument(L"Select the actual guest interface unicast MAC address.");
        return result;
    }
    bool Static() const{return Mode.SelectedIndex()==0;}
    std::string Target() const{return winrt::to_string(TargetMac.Text());}
    void Buttons()
    {
        if(Closed)return;
        bool known=!QueriedMac.empty();
        bool selected=false;try{selected=known&&CanonicalMac(Target())==QueriedMac;}catch(...){}
        bool persistent=Capabilities.value("Persistent",false);
        bool enabled=Static()?Capabilities.value("Static",false):Capabilities.value("Dhcp",false);
        Query.IsEnabled(!Busy);TargetMac.IsEnabled(!Busy);Mode.IsEnabled(!Busy&&known);
        StaticItem.IsEnabled(known&&Capabilities.value("Static",false));
        DhcpItem.IsEnabled(known&&Capabilities.value("Dhcp",false));
        Address.IsEnabled(!Busy&&known&&Static()&&enabled);Prefix.IsEnabled(Address.IsEnabled());Gateway.IsEnabled(Address.IsEnabled());
        Dns.IsEnabled(Address.IsEnabled()&&Capabilities.value("Dns",false));
        Acknowledge.Visibility(!known||persistent?winrt::Windows::UI::Xaml::Visibility::Collapsed:winrt::Windows::UI::Xaml::Visibility::Visible);
        Acknowledge.IsEnabled(!Busy&&known&&!persistent);
        Apply.IsEnabled(!Busy&&selected&&enabled&&(persistent||Acknowledge.IsChecked().Value()));
    }
    void Fill(Json const& value,bool populate)
    {
        Capabilities=value.at("Capabilities");
        QueriedMac=CanonicalMac(value.at("AdapterMac").get<std::string>());
        std::wstring current=std::wstring(Text(L"Current mode: ",L"当前模式："));
        auto mode=value.value("Mode",std::string("Unknown"));
        current+=mode=="Dhcp"?std::wstring(Text(L"DHCP",L"DHCP")):mode=="Static"?std::wstring(Text(L"Static",L"静态")):std::wstring(Text(L"Unknown (address inventory cannot identify DHCP ownership)",L"未知（地址列表无法确定 DHCP 管理状态）"));
        for(auto const& address:value.value("Addresses",Json::array()))
        {
            current+=L"\n";current+=winrt::to_hstring(address.at("Address").get<std::string>()).c_str();
            auto prefix=address.value("PrefixLength",Json(nullptr));
            if(!prefix.is_null()){current+=L"/";current+=winrt::to_hstring(prefix.dump()).c_str();}
        }
        Current.Text(current);
        Limit.Text(Capabilities.value("Persistent",false)
            ?Text(L"Guest settings persist after restart. An empty DNS list uses automatic DNS.",L"客体设置在重启后保留。DNS 留空表示自动获取 DNS。")
            :Text(L"Runtime static IPv4 only. Restarting the guest or its network manager may replace these settings. DHCP switching and DNS changes are unavailable.",L"仅支持临时静态 IPv4。客体重启或网络管理服务可能覆盖设置；不支持切换 DHCP 或修改 DNS。"));
        if(populate)
        {
            Mode.SelectedIndex(mode=="Dhcp"&&Capabilities.value("Dhcp",false)?1:0);
            auto addresses=value.value("Addresses",Json::array());
            if(!addresses.empty())
            {
                Address.Text(winrt::to_hstring(addresses.at(0).at("Address").get<std::string>()));
                auto prefix=addresses.at(0).value("PrefixLength",Json(nullptr));
                if(!prefix.is_null())Prefix.Text(winrt::to_hstring(prefix.dump()));
            }
            Gateway.Text(L"");
            auto routes=value.value("DefaultRoutes",Json::array());
            if(!routes.empty())Gateway.Text(winrt::to_hstring(routes.at(0).value("Gateway",routes.at(0).value("gateway",std::string()))));
            std::string dns;
            for(auto const& server:value.value("DnsServers",Json::array())){if(!dns.empty())dns+=' ';dns+=server.get<std::string>();}
            Dns.Text(winrt::to_hstring(dns));
        }
        Buttons();
    }
    static winrt::Windows::Foundation::IAsyncAction Run(std::shared_ptr<GuestIPv4View> self,bool update)
    {
        if(self->Closed||self->Busy)co_return;
        auto revision=self->Revision;
        auto ui=winrt::apartment_context();winrt::hstring error;
        Json settings;std::string target;
        try
        {
            target=CanonicalMac(self->Target());
            settings={{"AdapterMac",target}};
            if(update)
            {
                if(!self->Apply.IsEnabled()||self->QueriedMac!=target)co_return;
                settings["Mode"]=self->Static()?"Static":"Dhcp";
                if(self->Static())
                {
                    auto prefix=winrt::to_string(self->Prefix.Text());
                    if(prefix.empty()||prefix.size()>2||!std::all_of(prefix.begin(),prefix.end(),[](char c){return c>='0'&&c<='9';})||std::stoul(prefix)<1||std::stoul(prefix)>32)
                        throw winrt::hresult_invalid_argument(self->Text(L"Prefix length must be between 1 and 32.",L"前缀长度必须为 1 至 32。"));
                    Json dns=Json::array();
                    if(self->Capabilities.value("Dns",false))
                    {
                        auto raw=winrt::to_string(self->Dns.Text());for(auto& c:raw)if(c==','||c==';')c=' ';
                        std::istringstream words(raw);for(std::string word;words>>word;)dns.push_back(word);
                    }
                    settings["Address"]=winrt::to_string(self->Address.Text());settings["PrefixLength"]=std::stoul(prefix);
                    settings["Gateway"]=winrt::to_string(self->Gateway.Text());settings["DnsServers"]=dns;
                    settings["AllowNonPersistent"]=self->Acknowledge.IsChecked().Value();
                }
            }
            self->Busy=true;self->Buttons();
            self->Status.Text(update?self->Text(L"Applying guest IPv4 settings…",L"正在应用客体 IPv4 设置…"):self->Text(L"Querying the selected guest interface…",L"正在查询所选客体接口…"));
            // Invalidate authorization to apply until this explicit request succeeds.
            if(!update){self->QueriedMac.clear();self->Acknowledge.IsChecked(false);}
            auto execute=self->Execute;
            co_await winrt::resume_background();
            auto result=execute(update?"Update":"Query",settings);
            co_await ui;
            if(self->Closed||self->Revision!=revision)co_return;
            if(CanonicalMac(self->Target())!=target)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),self->Text(L"The selected MAC changed. Query again.",L"所选 MAC 已更改，请重新查询。"));
            if(CanonicalMac(result.at("AdapterMac").get<std::string>())!=target)throw winrt::hresult_invalid_argument(L"Guest replied for a different adapter.");
            self->Fill(result,!update);
            self->Status.Text(update?self->Text(L"Applied. Current guest state is shown above.",L"已应用，上方显示客体当前状态。") :self->Text(L"Query completed. Review the settings before applying.",L"查询完成，请检查设置后应用。"));
        }
        catch(winrt::hresult_error const& failure){error=failure.message();}
        catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}
        catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        co_await ui;
        if(self->Closed||self->Revision!=revision)co_return;
        self->Busy=false;
        if(!error.empty())
        {
            self->QueriedMac.clear();
            self->Capabilities=Json::object();
            self->Status.Text(winrt::hstring(std::wstring(self->Text(L"Request failed. Query current state before retrying; an interrupted update may have applied partially. ",L"请求失败。请先查询当前状态再重试；中断的操作可能已部分应用。"))+error.c_str()));
        }
        self->Buttons();
    }
    static winrt::fire_and_forget Start(std::shared_ptr<GuestIPv4View> self,bool update)
    {
        // A dispatcher can disappear while an operation is returning from the
        // background thread. Never let that teardown exception terminate the app.
        try{co_await Run(std::move(self),update);}catch(...){}
    }
public:
    static std::shared_ptr<GuestIPv4View> Create(StackPanel const& parent,std::function<std::string()> mac,GuestIPv4Execute execute)
    {
        auto self=std::make_shared<GuestIPv4View>();self->Mac=std::move(mac);self->Execute=std::move(execute);
        self->Panel.Spacing(8);self->Panel.Margin({0,8,0,8});
        StackPanel group;group.Spacing(8);group.Margin({0,12,0,12});
        winrt::Windows::UI::Xaml::Controls::Primitives::ToggleButton expand;
        expand.IsChecked(false);expand.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);
        StackPanel heading;heading.Orientation(winrt::Windows::UI::Xaml::Controls::Orientation::Horizontal);heading.Spacing(8);
        winrt::Windows::UI::Xaml::Controls::FontIcon icon;icon.Glyph(L"\uE774");heading.Children().Append(icon);
        TextBlock title;title.Text(self->Text(L"Guest Tool · IPv4 configuration",L"Guest Tool · 客体 IPv4 配置"));heading.Children().Append(title);
        winrt::Windows::UI::Xaml::Controls::FontIcon chevron;chevron.Glyph(L"\uE76C");heading.Children().Append(chevron);
        expand.Content(heading);
        winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(expand,title.Text());
        self->Panel.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);
        expand.Checked([panel=self->Panel,chevron](auto const&,auto const&){panel.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);chevron.Glyph(L"\uE70D");});
        expand.Unchecked([panel=self->Panel,chevron](auto const&,auto const&){panel.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);chevron.Glyph(L"\uE76C");});
        group.Children().Append(expand);group.Children().Append(self->Panel);
        TextBlock note;note.Text(self->Text(L"Query and configure the running guest interface matching this actual MAC. Apply changes immediately inside the guest; DHCP reservations are configured separately on the switch.",L"按实际 MAC 查询和配置运行中的客体接口。应用后立即修改客体内的网络设置；交换机 DHCP 地址保留需单独设置。"));note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);self->Panel.Children().Append(note);
        self->TargetMac.Header(winrt::box_value(self->Text(L"Actual guest interface MAC",L"客体接口的实际 MAC")));self->TargetMac.MaxLength(32);self->TargetMac.Text(winrt::to_hstring(self->Mac()));self->TargetMac.PlaceholderText(L"00-15-5D-12-34-56");self->Panel.Children().Append(self->TargetMac);
        TextBlock macNote;macNote.Text(self->Text(L"For a dynamic MAC, enter the address currently observed inside this guest interface. This target field does not change the adapter MAC configuration.",L"使用动态 MAC 时，请输入客体内此接口当前显示的地址。此目标字段不会修改网卡的 MAC 配置。"));macNote.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);self->Panel.Children().Append(macNote);
        self->Query.Content(winrt::box_value(self->Text(L"Query guest IPv4",L"查询客体 IPv4")));self->Panel.Children().Append(self->Query);
        self->Current.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);self->Current.IsTextSelectionEnabled(true);self->Panel.Children().Append(self->Current);
        self->StaticItem.Content(winrt::box_value(self->Text(L"Static IPv4",L"静态 IPv4")));self->DhcpItem.Content(winrt::box_value(L"DHCP"));
        self->Mode.Header(winrt::box_value(self->Text(L"Guest address assignment",L"客体地址分配方式")));self->Mode.Items().Append(self->StaticItem);self->Mode.Items().Append(self->DhcpItem);self->Mode.SelectedIndex(0);self->Panel.Children().Append(self->Mode);
        auto field=[&](TextBox box,wchar_t const* en,wchar_t const* zh,wchar_t const* placeholder){box.Header(winrt::box_value(self->Text(en,zh)));box.PlaceholderText(placeholder);box.MaxLength(512);self->Panel.Children().Append(box);};
        field(self->Address,L"IPv4 address",L"IPv4 地址",L"192.0.2.10");field(self->Prefix,L"Prefix length",L"前缀长度",L"24");self->Prefix.MaxLength(2);
        field(self->Gateway,L"Default gateway (optional)",L"默认网关（可选）",L"192.0.2.1");field(self->Dns,L"IPv4 DNS servers (space or comma separated)",L"IPv4 DNS 服务器（空格或逗号分隔）",L"192.0.2.53");
        self->Limit.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);self->Panel.Children().Append(self->Limit);
        self->Acknowledge.IsChecked(false);self->Acknowledge.Content(winrt::box_value(self->Text(L"I accept runtime-only settings that may be replaced by the guest network manager or after restart.",L"我接受仅临时生效的设置，客体网络管理服务或重启可能覆盖这些设置。")));self->Panel.Children().Append(self->Acknowledge);
        self->Apply.Content(winrt::box_value(self->Text(L"Apply inside guest",L"应用到客体")));self->Panel.Children().Append(self->Apply);
        self->Status.Text(self->Text(L"Query the running guest to discover supported changes.",L"请先查询运行中的客体以获取支持的操作。"));self->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);self->Status.IsTextSelectionEnabled(true);self->Panel.Children().Append(self->Status);
        std::weak_ptr<GuestIPv4View> weak=self;
        self->Query.Click([weak](auto const&,auto const&){if(auto view=weak.lock())Start(view,false);});
        self->Apply.Click([weak](auto const&,auto const&){if(auto view=weak.lock())Start(view,true);});
        auto refresh=[weak](auto const&,auto const&){if(auto view=weak.lock())view->Buttons();};
        self->TargetMac.TextChanged([weak](auto const&,auto const&){if(auto view=weak.lock())view->InvalidateTarget();});
        self->Mode.SelectionChanged(refresh);self->Acknowledge.Checked(refresh);self->Acknowledge.Unchecked(refresh);
        self->Panel.Unloaded([weak](auto const&,auto const&){if(auto view=weak.lock()){view->Closed=true;++view->Revision;}});
        self->Panel.Loaded([weak](auto const&,auto const&){if(auto view=weak.lock()){view->Closed=false;view->Busy=false;view->QueriedMac.clear();view->Buttons();}});
        self->Buttons();parent.Children().Append(group);return self;
    }
    void InvalidateTarget()
    {
        if(Closed)return;
        QueriedMac.clear();Capabilities=Json::object();Acknowledge.IsChecked(false);
        Current.Text(L"");Limit.Text(L"");
        Status.Text(Text(L"The MAC changed. Query the running guest again.",L"MAC 已更改，请重新查询运行中的客体。"));Buttons();
    }
    void TargetChanged(){if(!Closed){TargetMac.Text(winrt::to_hstring(Mac()));InvalidateTarget();}}
};
}
