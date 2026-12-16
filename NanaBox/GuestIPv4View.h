// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "MirroredNetworking.h"
#include "GuestIPv4NextReloadUi.h"
#include "RuntimeControlProtocol.h"
#include "RuntimeService.h"
#include "Utils.h"
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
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
    StackPanel PersistentPanel;
    TextBlock PersistentStatus,PersistentObservation,PersistentCopyStatus;
    Button PersistentInspect,PersistentSave,PersistentPrepare,PersistentCopy;
    GuestIPv4NextReloadUi::InitialDraftCopy DraftCopy;
    ComboBox PersistentMode;
    TextBox PersistentAddress,PersistentPrefix,PersistentGateway,PersistentDns,PersistentCandidate;
    CheckBox PersistentConsent;
    unsigned PersistentIndex=0;
    std::string InspectedRevision,InitialRevision;
    std::function<std::string()> Mac;
    GuestIPv4Execute Execute;
    Json Capabilities=Json::object();
    std::string QueriedMac;
    std::uint64_t Revision=0, TargetRevision=0;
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
    void ClearPersistentDraft()
    {
        DraftCopy.Clear();
        PersistentCandidate.Text(L"");
        PersistentCopyStatus.Text(L"");
    }
    void CopyPersistentDraft()
    {
        if(Closed||Busy||!PersistentCopy.IsEnabled()||DraftCopy.Contents().empty())return;
        bool copied=false;
        try
        {
            using namespace winrt::Windows::ApplicationModel::DataTransfer;
            DataPackage data;
            data.SetText(winrt::to_hstring(DraftCopy.Contents()));
            ClipboardContentOptions options;
            options.IsAllowedInHistory(false);
            options.IsRoamable(false);
            copied=Clipboard::SetContentWithOptions(data,options);
        }
        catch(...){}
        PersistentCopyStatus.Text(copied?
            Text(L"Draft copied. No settings were written or activated.",L"已复制草稿。未写入或激活设置。"):
            Text(L"Could not copy the draft. You can select it manually.",L"无法复制草稿，可手动选择草稿文本。"));
    }
    void ClearPersistentInspection()
    {
        InspectedRevision.clear();InitialRevision.clear();
        PersistentObservation.Text(L"");ClearPersistentDraft();
        PersistentConsent.IsChecked(false);
    }
    void ClearPersistentTarget()
    {
        PersistentIndex=0;
        ClearPersistentInspection();
        PersistentMode.SelectedIndex(-1);
        PersistentAddress.Text(L"");PersistentPrefix.Text(L"");
        PersistentGateway.Text(L"");PersistentDns.Text(L"");
        PersistentStatus.Text(L"");
    }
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

        bool link=selected&&PersistentIndex!=0;
        bool inspected=link&&!InspectedRevision.empty();
        bool initial=link&&!InitialRevision.empty();
        bool persistentStatic=PersistentMode.SelectedIndex()==0;
        bool chosen=persistentStatic||PersistentMode.SelectedIndex()==1;
        PersistentPanel.Visibility(link?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
        PersistentInspect.IsEnabled(!Busy&&link);
        PersistentMode.IsEnabled(!Busy&&(inspected||initial));
        PersistentAddress.IsEnabled(!Busy&&(inspected||initial)&&persistentStatic);
        PersistentPrepare.IsEnabled(!Busy&&initial&&chosen);
        PersistentPrepare.Visibility(initial?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
        bool draftReady=initial&&!DraftCopy.Contents().empty();
        PersistentCandidate.Visibility(draftReady?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
        PersistentCopy.Visibility(PersistentCandidate.Visibility());
        PersistentCopy.IsEnabled(!Busy&&draftReady);
        PersistentPrefix.IsEnabled(PersistentAddress.IsEnabled());PersistentGateway.IsEnabled(PersistentAddress.IsEnabled());
        PersistentDns.IsEnabled(PersistentAddress.IsEnabled());
        PersistentConsent.IsEnabled(!Busy&&inspected&&chosen);
        PersistentSave.IsEnabled(!Busy&&inspected&&chosen&&PersistentConsent.IsChecked().Value());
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
    winrt::hstring SetupBlockerText(GuestIPv4NextReloadUi::SetupBlocker blocker) const
    {
        using GuestIPv4NextReloadUi::SetupBlocker;
        switch(blocker)
        {
        case SetupBlocker::ManagerUnavailable:
            return Text(L"Cannot read this link's networkd state. Check whether systemd-networkd is available in the guest.",L"无法读取此接口的 networkd 状态。请检查客体内是否可用 systemd-networkd。");
        case SetupBlocker::IdentityMismatch:
        case SetupBlocker::EvidenceChanged:
            return Text(L"The link or profile changed or could not be identified. Query the guest interface again.",L"接口或配置已更改，或无法确认身份。请重新查询客体接口。");
        case SetupBlocker::UnmanagedByNetworkd:
            return Text(L"networkd does not manage this link. Another manager may control it. Nothing was created or changed.",L"networkd 不管理此接口；它可能由其他服务管理。未创建或变更任何配置。");
        case SetupBlocker::ProfileMissing:
            return Text(L"No owned profile file exists for this link. Initial provisioning must be done separately by the guest administrator.",L"此接口没有 HCSBox 管理的配置文件。请由客体管理员单独完成首次配置。");
        case SetupBlocker::UnsafeProfile:
        case SetupBlocker::NonCanonicalProfile:
            return Text(L"The candidate file is not a trusted standard HCSBox profile. Have the guest administrator inspect it; it will not be adopted or overwritten.",L"候选文件不是可信的标准 HCSBox 配置。请由客体管理员检查；不会接管或覆盖。");
        case SetupBlocker::ForeignProfile:
            return Text(L"networkd has selected another profile for this link. HCSBox cannot take over that profile.",L"networkd 已为此接口选用其他配置，HCSBox 不会接管。");
        case SetupBlocker::SelectionUnconfirmed:
            return Text(L"The owned profile is not confirmed active in networkd. Ask the guest administrator to verify the selected profile.",L"尚未确认 networkd 已选用此配置。请由客体管理员核对。");
        case SetupBlocker::MissingDropInEvidence:
        case SetupBlocker::DropIns:
            return Text(L"Profile overrides are present or could not be ruled out. Check networkd version and drop-ins; no editable profile was authorized.",L"配置存在覆盖项或无法排除覆盖。请检查 networkd 版本和 drop-in 配置；未授权编辑。");
        default:
            return {};
        }
    }
    winrt::hstring ObservationText(GuestIPv4NextReloadUi::Observation const& observed) const
    {
        using GuestIPv4NextReloadUi::ObservationKind;
        switch(observed.Kind)
        {
        case ObservationKind::StaticMatches:
            return Text(L"On this link, the observed address/prefix, default route and DNS state match the saved static profile. Connectivity was not tested.",
                L"networkd 在此接口观察到的静态地址、默认路由和 DNS 与已保存配置一致。未测试连通性。");
        case ObservationKind::StaticDiffers:
        {
            std::wstring labels;
            auto add=[&](bool differs,wchar_t const* en,wchar_t const* zh)
            {
                if(!differs)return;
                if(!labels.empty())labels+=Chinese?L"、":L", ";
                labels+=Text(en,zh).c_str();
            };
            add(observed.AddressDiffers,L"address/prefix",L"地址／前缀");
            add(observed.RouteDiffers,L"default route",L"默认路由");
            add(observed.DnsDiffers,L"DNS",L"DNS");
            return winrt::hstring(std::wstring(Text(L"Observed IPv4 differs from the saved profile: ",
                L"观察到的 IPv4 与已保存配置不同："))+labels);
        }
        case ObservationKind::DhcpAddressObserved:
            return Text(L"networkd observed a DHCPv4 address on this link. Lease health, routing and DNS are not verified.",
                L"networkd 在此接口观察到 DHCPv4 地址。未验证租约状态、路由或 DNS。");
        case ObservationKind::DhcpDiffers:
            return Text(L"Observed IPv4 differs from the saved DHCP profile: networkd reports a configured non-DHCP address or more than one configured IPv4 address.",
                L"观察到的 IPv4 与已保存的 DHCP 配置不同：networkd 报告已配置的非 DHCP 地址，或报告多个已配置的 IPv4 地址。");
        case ObservationKind::DhcpAddressPending:
            return Text(L"networkd reports IPv4 addresses but does not yet confirm exactly one ready DHCPv4 address.",
                L"networkd 报告了 IPv4 地址，但尚未确认仅有一个已就绪的 DHCPv4 地址。");
        case ObservationKind::DhcpAddressNotObserved:
            return Text(L"networkd reports no IPv4 addresses on this link. A DHCP lease was not verified.",
                L"networkd 报告此接口没有 IPv4 地址。未验证 DHCP 租约。");
        case ObservationKind::ObservationChanged:
            return Text(L"IPv4 evidence changed during inspection. Inspect again once the link settles.",
                L"检查期间 IPv4 观测结果发生变化。请在接口状态稳定后重新检查。");
        default:
            return Text(L"This inspection could not verify live IPv4 against the saved profile.",
                L"此次检查未能验证当前 IPv4 是否与已保存配置一致。");
        }
    }
    static winrt::Windows::Foundation::IAsyncAction RunPersistent(std::shared_ptr<GuestIPv4View> self,bool save,bool prepare)
    {
        using namespace NanaBox::GuestIPv4NextReloadUi;
        if(self->Closed||self->Busy||!(prepare?self->PersistentPrepare.IsEnabled():
            save?self->PersistentSave.IsEnabled():self->PersistentInspect.IsEnabled()))co_return;
        auto revision=self->Revision, targetRevision=self->TargetRevision;
        auto ui=winrt::apartment_context();
        auto index=self->PersistentIndex;
        auto target=self->QueriedMac;
        auto inspected=prepare?self->InitialRevision:self->InspectedRevision;
        self->ClearPersistentInspection(); // Never replay a receipt after an attempted save.
        auto draftRevision=self->DraftCopy.Revision();
        bool dispatched=false;
        winrt::hstring error;
        try
        {
            if(!index||target.empty()||CanonicalMac(self->Target())!=target)
                throw winrt::hresult_invalid_argument(self->Text(L"Query this Linux interface again.",L"请重新查询此 Linux 接口。"));
            Json settings={{"AdapterMac",target},{"InterfaceIndex",index}};
            if(save||prepare)
            {
                if(!ValidRevision(inspected))throw winrt::hresult_invalid_argument();
                auto selected=self->PersistentMode.SelectedIndex();
                if(selected!=0&&selected!=1)throw winrt::hresult_invalid_argument();
                try
                {
                    auto makeSettings=prepare?&PrepareSettings<Json>:&SaveSettings<Json>;
                    settings=makeSettings(target,index,inspected,selected==0,
                        winrt::to_string(self->PersistentAddress.Text()),
                        winrt::to_string(self->PersistentPrefix.Text()),winrt::to_string(self->PersistentGateway.Text()),
                        winrt::to_string(self->PersistentDns.Text()));
                }
                catch(std::invalid_argument const&)
                {
                    throw winrt::hresult_invalid_argument(self->Text(
                        L"Enter usable IPv4 values: prefix 1–32, optional different gateway in the same subnet, and at most 16 unique DNS servers.",
                        L"请输入有效的 IPv4 参数：前缀 1–32，可选网关须位于同一子网且与地址不同，DNS 服务器最多 16 个且不能重复。"));
                }
            }
            self->Busy=true;self->Buttons();
            self->PersistentStatus.Text(prepare?self->Text(L"Rendering a read-only profile candidate…",L"正在生成只读配置草稿…"):
                save?self->Text(L"Saving the profile for the next reload…",L"正在保存配置，供下次重新加载使用…"):
                self->Text(L"Checking ownership of the selected networkd profile…",L"正在检查所选 networkd 配置文件的归属…"));
            auto execute=self->Execute;
            co_await winrt::resume_background();
            dispatched=true;
            auto result=execute(prepare?"PrepareInitialProfile":save?"SaveForNextReload":"InspectPersistent",settings);
            auto blocked=save||prepare?SetupBlocker::None:ReadSetupBlocker(result,target,index);
            auto returned=!prepare&&blocked==SetupBlocker::None?RequireReceipt(result,target,index,save):std::string();
            auto initial=save||prepare?std::string():PreparationRevision(result,target,index);
            auto draft=prepare?RequirePreparedProfile(result,settings):std::pair<std::string,std::string>{};
            auto observed=save||prepare||blocked!=SetupBlocker::None?Observation{}:ReadObservation(result);
            co_await ui;
            if(self->Closed||self->Revision!=revision)co_return;
            if(self->TargetRevision==targetRevision&&self->PersistentIndex==index&&self->QueriedMac==target&&CanonicalMac(self->Target())==target)
            {
                if(prepare)
                {
                    self->InitialRevision=std::move(inspected);
                    if(self->DraftCopy.SetVerified(draftRevision,std::move(draft.second)))
                    {
                        self->PersistentCandidate.Text(winrt::to_hstring(self->DraftCopy.Contents()));
                        std::wstring status=self->Text(
                            L"Draft only. Nothing was written or activated. Another manager may control this link; a guest administrator must review any installation. Candidate filename: ",
                            L"仅为草稿。未写入或激活任何设置。此接口可能由其他服务管理；安装前须由客体管理员检查。候选文件名：").c_str();
                        status+=winrt::to_hstring(draft.first).c_str();
                        self->PersistentStatus.Text(winrt::hstring(status));
                    }
                    else self->PersistentStatus.Text(self->Text(
                        L"Settings changed while rendering. Render a new draft before copying.",
                        L"生成期间设置已更改。请重新生成草稿再复制。"));
                }
                else if(!save)
                {
                    self->InspectedRevision=std::move(returned);
                    self->InitialRevision=std::move(initial);
                    self->PersistentObservation.Text(blocked==SetupBlocker::None?self->ObservationText(observed):winrt::hstring{});
                }
                if(prepare) {}
                else if(blocked!=SetupBlocker::None)
                    self->PersistentStatus.Text(self->InitialRevision.empty()?self->SetupBlockerText(blocked):
                        self->Text(L"networkd does not manage this Ethernet link. You can render a draft only; verify other managers with the guest administrator.",
                            L"networkd 不管理此以太网接口。仅可生成草稿；请由客体管理员核对其他网络管理服务。"));
                else self->PersistentStatus.Text(save?
                    self->Text(L"Profile file saved for the next networkd reload. Live IPv4 was not changed. Effective settings have not been verified.",
                        L"配置文件已保存，供 networkd 下次重新加载。当前 IPv4 未更改，实际生效的设置尚未验证。"):
                    self->Text(L"Existing HCSBox-owned profile verified. Choose the settings to save, then confirm. Current live settings are not copied.",
                        L"已验证现有配置文件归 HCSBox 管理。请选择要保存的设置并确认，不会复制当前运行设置。"));
            }
        }
        catch(winrt::hresult_error const& failure){error=failure.message();}
        catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}
        catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        co_await ui;
        if(self->Closed||self->Revision!=revision)co_return;
        self->Busy=false;
        if(self->TargetRevision==targetRevision&&self->PersistentIndex==index&&self->QueriedMac==target&&!error.empty())
        {
            auto explanation=prepare?
                self->Text(L"No draft was verified. Inspect this interface again. No settings were written. ",
                    L"未验证到草稿。请重新检查此接口。未写入设置。"):
                save?(dispatched?
                self->Text(L"Save not confirmed. Inspect the selected profile again before retrying. This action does not request a reload. ",
                    L"未确认保存成功。重试前请重新检查所选配置文件。此操作不会请求重新加载。"):
                self->Text(L"Nothing was sent. Correct the settings, then inspect the selected profile again. ",
                    L"未发送请求。请修正设置后重新检查所选配置文件。")):
                self->Text(L"No editable profile was verified. An existing HCSBox-owned profile and a compatible Linux Guest Tool are required. ",
                    L"未验证到可编辑的配置文件。需要已有的 HCSBox 管理配置文件和兼容的 Linux Guest Tool。");
            self->PersistentStatus.Text(winrt::hstring(std::wstring(explanation)+error.c_str()));
        }
        self->Buttons();
    }
    static winrt::fire_and_forget StartPersistent(std::shared_ptr<GuestIPv4View> self,bool save,bool prepare=false)
    {
        try{co_await RunPersistent(std::move(self),save,prepare);}catch(...){}
    }
    static winrt::Windows::Foundation::IAsyncAction Run(std::shared_ptr<GuestIPv4View> self,bool update)
    {
        if(self->Closed||self->Busy)co_return;
        auto revision=self->Revision, targetRevision=self->TargetRevision;
        auto ui=winrt::apartment_context();winrt::hstring error;
        if(!update)self->ClearPersistentTarget();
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
            if(update)self->ClearPersistentTarget(); // Immediate edits cannot reuse a persistent-profile receipt.
            self->Busy=true;self->Buttons();
            self->Status.Text(update?self->Text(L"Applying guest IPv4 settings…",L"正在应用客体 IPv4 设置…"):self->Text(L"Querying the selected guest interface…",L"正在查询所选客体接口…"));
            // Invalidate authorization to apply until this explicit request succeeds.
            if(!update){self->QueriedMac.clear();self->Acknowledge.IsChecked(false);}
            auto execute=self->Execute;
            co_await winrt::resume_background();
            auto result=execute(update?"Update":"Query",settings);
            co_await ui;
            if(self->Closed||self->Revision!=revision)co_return;
            if(self->TargetRevision!=targetRevision||CanonicalMac(self->Target())!=target)
            {self->Busy=false;self->Buttons();co_return;}
            if(CanonicalMac(result.at("AdapterMac").get<std::string>())!=target)throw winrt::hresult_invalid_argument(L"Guest replied for a different adapter.");
            self->Fill(result,!update);
            if(!update)
            {
                self->PersistentIndex=GuestIPv4NextReloadUi::Index(result);
                if(self->PersistentIndex)
                    self->PersistentStatus.Text(self->Text(L"Inspect the existing profile first. Saving will not reload networkd.",
                        L"请先检查现有配置文件。保存不会重新加载 networkd。"));
            }
            self->Status.Text(update?self->Text(L"Applied. Current guest state is shown above.",L"已应用，上方显示客体当前状态。") :self->Text(L"Query completed. Review the settings before applying.",L"查询完成，请检查设置后应用。"));
        }
        catch(winrt::hresult_error const& failure){error=failure.message();}
        catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}
        catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
        co_await ui;
        if(self->Closed||self->Revision!=revision)co_return;
        self->Busy=false;
        if(self->TargetRevision==targetRevision&&!error.empty())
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
        self->PersistentPanel.Spacing(8);self->PersistentPanel.Margin({0,12,0,0});
        TextBlock profileTitle;
        profileTitle.Text(self->Text(L"Linux networkd · Next reload only",L"Linux networkd · 仅在下次重新加载时生效"));
        self->PersistentPanel.Children().Append(profileTitle);
        TextBlock profileNote;
        profileNote.Text(self->Text(L"Edit only an existing HCSBox-owned profile for this Linux interface. Save does not apply changes now or create a profile.",
            L"只能编辑此 Linux 接口现有的 HCSBox 管理配置文件。保存不会立即应用设置，也不会创建配置文件。"));
        profileNote.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        self->PersistentPanel.Children().Append(profileNote);
        self->PersistentInspect.Content(winrt::box_value(self->Text(L"Inspect networkd profile",L"检查 networkd 配置文件")));
        self->PersistentPanel.Children().Append(self->PersistentInspect);
        self->PersistentMode.Header(winrt::box_value(self->Text(L"IPv4 mode for next reload",L"下次重新加载时的 IPv4 模式")));
        ComboBoxItem profileStatic,profileDhcp;
        profileStatic.Content(winrt::box_value(self->Text(L"Static IPv4",L"静态 IPv4")));
        profileDhcp.Content(winrt::box_value(L"DHCP"));
        self->PersistentMode.Items().Append(profileStatic);self->PersistentMode.Items().Append(profileDhcp);
        self->PersistentMode.SelectedIndex(-1);self->PersistentPanel.Children().Append(self->PersistentMode);
        auto profileField=[&](TextBox box,wchar_t const* en,wchar_t const* zh,int maximum)
        {box.Header(winrt::box_value(self->Text(en,zh)));box.MaxLength(maximum);self->PersistentPanel.Children().Append(box);};
        profileField(self->PersistentAddress,L"Profile IPv4 address",L"配置 IPv4 地址",15);
        profileField(self->PersistentPrefix,L"Profile prefix length",L"配置前缀长度",2);
        profileField(self->PersistentGateway,L"Profile gateway (optional)",L"配置网关（可选）",15);
        profileField(self->PersistentDns,L"Profile DNS (optional, space or comma separated)",L"配置 DNS（可选，空格或逗号分隔）",512);
        self->PersistentConsent.IsChecked(false);
        self->PersistentConsent.Content(winrt::box_value(self->Text(L"I confirm these settings may take effect at the next networkd reload and interrupt guest connectivity.",
            L"我确认这些设置可能在 networkd 下次重新加载时生效，并可能中断客体网络。")));
        self->PersistentPanel.Children().Append(self->PersistentConsent);
        self->PersistentSave.Content(winrt::box_value(self->Text(L"Save for next reload",L"保存供下次重新加载")));
        self->PersistentPanel.Children().Append(self->PersistentSave);
        self->PersistentPrepare.Content(winrt::box_value(self->Text(L"Render initial profile draft",L"生成初始配置草稿")));
        self->PersistentPanel.Children().Append(self->PersistentPrepare);
        self->PersistentCandidate.IsReadOnly(true);self->PersistentCandidate.AcceptsReturn(true);
        self->PersistentCandidate.Header(winrt::box_value(self->Text(L"Candidate content (not installed)",L"候选内容（未安装）")));
        self->PersistentPanel.Children().Append(self->PersistentCandidate);
        self->PersistentCopy.Content(winrt::box_value(self->Text(L"Copy draft to clipboard",L"复制草稿到剪贴板")));
        self->PersistentPanel.Children().Append(self->PersistentCopy);
        self->PersistentCopyStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        self->PersistentPanel.Children().Append(self->PersistentCopyStatus);
        self->PersistentStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        self->PersistentStatus.IsTextSelectionEnabled(true);self->PersistentPanel.Children().Append(self->PersistentStatus);
        self->PersistentObservation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
        self->PersistentObservation.IsTextSelectionEnabled(true);
        self->PersistentPanel.Children().Append(self->PersistentObservation);
        self->Panel.Children().Append(self->PersistentPanel);
        std::weak_ptr<GuestIPv4View> weak=self;
        self->Query.Click([weak](auto const&,auto const&){if(auto view=weak.lock())Start(view,false);});
        self->Apply.Click([weak](auto const&,auto const&){if(auto view=weak.lock())Start(view,true);});
        self->PersistentInspect.Click([weak](auto const&,auto const&){if(auto view=weak.lock())StartPersistent(view,false);});
        self->PersistentSave.Click([weak](auto const&,auto const&){if(auto view=weak.lock())StartPersistent(view,true);});
        self->PersistentPrepare.Click([weak](auto const&,auto const&){if(auto view=weak.lock())StartPersistent(view,false,true);});
        self->PersistentCopy.Click([weak](auto const&,auto const&){if(auto view=weak.lock())view->CopyPersistentDraft();});
        auto refresh=[weak](auto const&,auto const&){if(auto view=weak.lock())view->Buttons();};
        self->TargetMac.TextChanged([weak](auto const&,auto const&){if(auto view=weak.lock())view->InvalidateTarget();});
        self->Mode.SelectionChanged(refresh);self->Acknowledge.Checked(refresh);self->Acknowledge.Unchecked(refresh);
        self->PersistentConsent.Checked(refresh);self->PersistentConsent.Unchecked(refresh);
        auto draftChanged=[weak](auto const&,auto const&){if(auto view=weak.lock()){
            const bool hadDraft=!view->DraftCopy.Contents().empty();
            view->ClearPersistentDraft();
            if(hadDraft)view->PersistentStatus.Text(view->Text(
                L"Settings changed. Render a new draft before copying.",L"设置已更改。请重新生成草稿再复制。"));
            view->PersistentConsent.IsChecked(false);view->Buttons();}};
        self->PersistentMode.SelectionChanged(draftChanged);self->PersistentAddress.TextChanged(draftChanged);
        self->PersistentPrefix.TextChanged(draftChanged);self->PersistentGateway.TextChanged(draftChanged);self->PersistentDns.TextChanged(draftChanged);
        self->Panel.Unloaded([weak](auto const&,auto const&){if(auto view=weak.lock()){view->Closed=true;++view->Revision;view->DraftCopy.Clear();}});
        self->Panel.Loaded([weak](auto const&,auto const&){if(auto view=weak.lock()){view->Closed=false;view->Busy=false;view->QueriedMac.clear();view->ClearPersistentTarget();view->Buttons();}});
        self->Buttons();parent.Children().Append(group);return self;
    }
    void InvalidateTarget()
    {
        if(Closed)return;
        ++TargetRevision;
        QueriedMac.clear();Capabilities=Json::object();Acknowledge.IsChecked(false);
        ClearPersistentTarget();
        Current.Text(L"");Limit.Text(L"");
        Status.Text(Text(L"The MAC changed. Query the running guest again.",L"MAC 已更改，请重新查询运行中的客体。"));Buttons();
    }
    void TargetChanged(){if(!Closed){TargetMac.Text(winrt::to_hstring(Mac()));InvalidateTarget();}}
};
}
