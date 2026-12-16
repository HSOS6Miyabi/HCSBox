// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciNative.h"
#include "VirtualPciLiveWire.h"
#include "VirtualPciInspectionPresentation.h"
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
            std::uint64_t InspectionTicket = 0;
            TextBlock InspectionStatus;
        };
        Panel Root, Overview, DeviceList;
        std::vector<std::shared_ptr<DeviceRow>> Rows;
        std::function<void()> OnChanged;
        using LiveAction=std::function<nlohmann::json(nlohmann::json const&)>;
        std::function<LiveAction()> BindLive;
    private:
        CheckBox Enabled;
        TextBox AdmissionStatus;
        Panel ShownDevice{nullptr};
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
        winrt::fire_and_forget RunLive(std::string action,std::string id)
        {
            auto output=AdmissionStatus;auto ui=winrt::apartment_context();
            LiveAction execute;nlohmann::json selected;
            try
            {
                if(!BindLive)throw winrt::hresult_illegal_method_call(L"No owned runtime is bound to this PCI editor.");
                execute=BindLive();
                if(action=="Add")selected=MakeHcsVirtualPciDevice(Read().Devices.at(id));
            }
            catch(winrt::hresult_error const& error){output.Text(error.message());co_return;}
            catch(std::exception const& error){output.Text(winrt::to_hstring(error.what()));co_return;}
            output.Text(T(L"Contacting the owned PCI runtime…",L"正在联系 PCI 运行时所有者…"));
            co_await winrt::resume_background();nlohmann::json result;
            try
            {
                auto query=nlohmann::json{{"Version",1},{"Action","Inspect"}};
                if(!id.empty())query["InstanceId"]=id;
                auto inspected=execute(query);
                if(!inspected.value("Success",false)||action=="Inspect"||(action=="Settle"&&inspected.value("RequestId",std::string()).empty()))result=inspected;
                else if(action=="ForcePowerOff")
                {
                    if(!inspected.value("Frozen",false))result=inspected;
                    else
                    {
                        // Preserve this inspected epoch across confirmation.
                        // A fresh owner/epoch is never substituted after Yes.
                        co_await ui;
                        winrt::Windows::UI::Xaml::Controls::ContentDialog confirm;
                        confirm.XamlRoot(output.XamlRoot());
                        confirm.Title(winrt::box_value(T(L"Force power off this exact runtime?",L"强制关闭这个确定的运行时？")));
                        auto details=winrt::to_string(winrt::hstring(T(L"Stops this VM and may lose unsaved guest data. The PCI submission is not claimed cancelled.",L"这会停止此虚拟机，可能丢失来宾中未保存的数据；不会声称 PCI 提交已被取消。")))+"\n"+
                            inspected.at("VmIdentity").get<std::string>()+"\nRuntime: "+inspected.at("RuntimeId").get<std::string>()+
                            "\nEpoch: "+std::to_string(::NanaBox::VirtualPciLive::Unsigned(inspected.at("Epoch")))+
                            "\nOwner PID: "+std::to_string(::NanaBox::VirtualPciLive::Unsigned(inspected.at("OwnerInstance").at("ProcessId")));
                        confirm.Content(winrt::box_value(winrt::to_hstring(details)));
                        confirm.PrimaryButtonText(T(L"Force power off",L"强制断电"));confirm.CloseButtonText(T(L"Cancel",L"取消"));
                        confirm.DefaultButton(winrt::Windows::UI::Xaml::Controls::ContentDialogButton::Close);
                        auto answer=co_await confirm.ShowAsync();
                        if(answer!=winrt::Windows::UI::Xaml::Controls::ContentDialogResult::Primary)result=inspected;
                        else
                        {
                            co_await winrt::resume_background();
                            result=execute({{"Version",1},{"Action","ForcePowerOff"},{"Confirmed",true},
                                {"RuntimeId",inspected.at("RuntimeId")},{"VmIdentity",inspected.at("VmIdentity")},{"Epoch",inspected.at("Epoch")},
                                {"OwnerInstance",inspected.at("OwnerInstance")}});
                        }
                    }
                }
                else
                {
                    GUID guid{};winrt::check_hresult(::CoCreateGuid(&guid));
                    auto request=nlohmann::json{{"Version",1},{"Action",action},{"RuntimeId",inspected.at("RuntimeId")},
                        {"VmIdentity",inspected.at("VmIdentity")},{"Epoch",inspected.at("Epoch")},
                        {"RequestId",action=="Settle"?inspected.at("RequestId"):nlohmann::json(CanonicalNativeCheckpointId(winrt::to_string(winrt::to_hstring(winrt::guid(guid)))))}};
                    if(action!="Settle")
                    {
                        request["ExpectedRevision"]=inspected.at("Revision");request["InstanceId"]=id;
                        if(action=="Add")request["Device"]=selected;
                        else request["ExpectedActiveDevice"]=inspected.at("ActiveDevices").at(id);
                    }
                    result=execute(request);
                }
            }
            catch(winrt::hresult_error const& error){result={{"Success",false},{"Message",winrt::to_string(error.message())},{"Recovery","Inspect/Settle the same operation. Do not assume a timed-out response means native failure."}};}
            catch(std::exception const& error){result={{"Success",false},{"Message",error.what()}};}
            try {co_await ui;output.Text(winrt::to_hstring(result.dump(2)));}
            catch(...) {/* The native journal remains authoritative if the page closed. */}
        }

        winrt::fire_and_forget InspectSelected(std::weak_ptr<DeviceRow> weak)
        {
            auto ui=winrt::apartment_context();
            LiveAction execute;std::string id;std::uint64_t ticket=0;
            {
                auto row=weak.lock();
                if(!row||row->Removed||row->Container.Visibility()!=winrt::Windows::UI::Xaml::Visibility::Visible)co_return;
                ticket=++row->InspectionTicket;
                try
                {
                    id=winrt::to_string(row->InstanceId.Text());
                    ValidateVirtualPciId(id);
                    if(!BindLive)throw winrt::hresult_illegal_method_call();
                    execute=BindLive();
                    row->InspectionStatus.Text(T(L"Reading the runtime owner’s PCI ledger…",L"正在读取运行时所有者的 PCI 台账…"));
                }
                catch(...)
                {
                    row->InspectionStatus.Text(T(L"Enter an exact PCI instance ID and select an owned runtime.",L"请输入准确的 PCI 实例 ID，并选择已有所有权的运行时。"));
                    co_return;
                }
            }

            co_await winrt::resume_background();
            namespace Presentation=VirtualPciInspectionPresentation;
            Presentation::Summary summary;
            try
            {
                auto reply=execute({{"Version",1},{"Action","Inspect"},{"InstanceId",id}});
                summary=Presentation::Parse(reply);
            }
            catch(...) {/* Leave the selection unavailable; no retry or fallback query. */}

            try
            {
                co_await ui;
                auto row=weak.lock();
                if(!row||!Presentation::Current(id,ticket,winrt::to_string(row->InstanceId.Text()),
                    row->InspectionTicket,!row->Removed&&row->Container.Visibility()==winrt::Windows::UI::Xaml::Visibility::Visible))co_return;
                using State=Presentation::LedgerState;
                auto label=T(L"Selected-instance ledger evidence is unavailable.",L"无法取得所选实例的台账证据。");
                switch(summary.State)
                {
                case State::Recorded:label=T(L"The owner ledger records this instance.",L"所有者台账记录了此实例。");break;
                case State::NotRecorded:label=T(L"No exact instance is recorded in the owner ledger.",L"所有者台账没有此准确实例的记录。");break;
                case State::UnknownOutcome:label=T(L"The native operation outcome for this instance is unknown.",L"此实例的本机操作结果未知。");break;
                case State::WrongSpelling:label=T(L"The instance ID spelling does not exactly match the ledger.",L"实例 ID 的拼写与台账不完全一致。");break;
                case State::Exited:label=T(L"This owned runtime epoch has exited.",L"此所有者运行时周期已退出。");break;
                default:break;
                }
                std::wstring text(label);
                if(summary.Publication==Presentation::PublicationState::ConfigurationCommitUnconfirmed)
                    text+=T(L" HCS reported completion for this instance, but the configuration commit is unconfirmed.",L" HCS 已报告此实例的操作完成，但尚未确认配置提交。");
                else if(summary.Publication==Presentation::PublicationState::FinalJournalPublicationUnconfirmed)
                    text+=T(L" The configuration update for this instance completed, but publication of the final journal record is unconfirmed.",L" 此实例的配置已更新，但尚未确认最终台账记录已写入。");
                text+=T(L" This does not verify current attachment, guest detection or workload success.",L" 此结果不验证当前挂载、来宾检测或工作负载是否成功。");
                row->InspectionStatus.Text(winrt::hstring(text));
            }
            catch(...) {/* The row may have closed while the request was in flight. */}
        }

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
            row->InstanceId.TextChanged([this,weak](auto const&, auto const&)
            {
                if(auto item=weak.lock()){++item->InspectionTicket;item->InspectionStatus.Text(L"");}
                Changed();
            });
            Button inspect;inspect.Content(winrt::box_value(T(L"Inspect this PCI instance",L"检查此 PCI 实例")));
            inspect.Click([this,weak](auto const&,auto const&){InspectSelected(weak);});
            row->Container.Children().Append(inspect);
            row->InspectionStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            row->Container.Children().Append(row->InspectionStatus);
            Button add; add.Content(winrt::box_value(T(L"Add function", L"添加功能")));
            add.Click([this, weak](auto const&, auto const&) { if (auto item = weak.lock()) AddFunction(item, {}); }); row->Container.Children().Append(add);
            Button remove; remove.Content(winrt::box_value(T(L"Remove PCI instance", L"移除 PCI 实例")));
            remove.Click([this, weak](auto const&, auto const&) { if (auto item = weak.lock()) { item->Removed = true; item->Container.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed); Changed(); } });
            row->Container.Children().Append(remove);
            for(auto operation:{std::string("Add"),std::string("Remove")})
            {
                Button live;live.Content(winrt::box_value(operation=="Add"?T(L"Add to running VM",L"添加到运行中的虚拟机"):T(L"Remove from running VM",L"从运行中的虚拟机移除")));
                live.Click([this,weak,operation](auto const&,auto const&){if(auto item=weak.lock())RunLive(operation,winrt::to_string(item->InstanceId.Text()));});
                row->Container.Children().Append(live);
            }
            DeviceList.Children().Append(row->Container); Rows.push_back(row);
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
            Note(Overview,T(L"Live actions change this owned running VM and save configuration after HCS completes. HCS completion does not verify guest readiness. Reload settings after success. Unknown native outcomes freeze other changes; Settle never replays Modify.",L"实时操作更改当前拥有的运行中虚拟机，并在 HCS 完成后保存配置。HCS 完成不代表来宾设备已就绪。成功后请重新加载设置。未知结果会冻结其他更改；结算不会重发 Modify。"));
            for(auto operation:{std::string("Inspect"),std::string("Settle")})
            {
                Button live;live.Content(winrt::box_value(operation=="Inspect"?T(L"Inspect live PCI state",L"检查实时 PCI 状态"):T(L"Settle pending PCI operation",L"结算待定 PCI 操作")));
                live.Click([this,operation](auto const&,auto const&){RunLive(operation,{});});Overview.Children().Append(live);
            }
            Button force;force.Content(winrt::box_value(T(L"Force power off inspected epoch (PCI recovery)",L"强制关闭已检查的运行时（PCI 恢复）")));
            force.Click([this](auto const&,auto const&){RunLive("ForcePowerOff",{});});Overview.Children().Append(force);
            for (auto const& [id, device] : value.Devices) AddDevice(id, device);
        }
        void Show(winrt::Windows::UI::Xaml::Controls::StackPanel const& selected)
        {
            auto const navigationChanged=ShownDevice!=selected;
            ShownDevice=selected;
            if(navigationChanged)
                for(auto const& row:Rows)
                {
                    ++row->InspectionTicket;
                    row->InspectionStatus.Text(L"");
                }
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
