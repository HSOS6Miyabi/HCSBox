// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CpuGroupInventoryReadback.h"
#include "NativeCheckpointRequest.h"
#include "HostCpuTopologyObservation.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <memory>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncAction ShowHostCpuGroupManager(winrt::Windows::UI::Xaml::FrameworkElement anchor,
        std::function<nlohmann::json(nlohmann::json const&)> execute,std::function<void(std::optional<std::string>)> selectForVm={})
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!execute)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;Controls::ComboBox Groups,Action;Controls::ListView Processors;
            Controls::TextBox Value;Controls::TextBlock Summary,Result;Controls::Button Refresh,Assign,Unassign;
            Json Inventory=Json::object();std::function<Json(Json const&)> Execute;std::function<void(std::optional<std::string>)> Select;
            bool Busy=false,Closed=false,Chinese=false,MutationUnverified=false,InventoryFresh=false;
            std::wstring Text(wchar_t const* english,wchar_t const* chinese)const{return Chinese?chinese:english;}
            std::string Operation()const{return winrt::to_string(winrt::unbox_value<winrt::hstring>(Action.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
            std::optional<Json> Selected()const
            {auto index=Groups.SelectedIndex();if(index<0||!Inventory.contains("Groups")||static_cast<std::size_t>(index)>=Inventory.at("Groups").size())return {};return Inventory.at("Groups").at(index);}
            void Form()
            {
                if(Closed)return;auto action=Operation();bool create=action=="CpuGroupCreate",remove=action=="CpuGroupDelete";
                const bool inspect=action=="CpuGroupInspectTopology";
                Processors.Visibility(create||inspect?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);
                auto selection=create?Controls::ListViewSelectionMode::Multiple:Controls::ListViewSelectionMode::None;
                if(Processors.SelectionMode()!=selection)Processors.SelectionMode(selection);
                Value.Visibility(create||remove||inspect?Xaml::Visibility::Collapsed:Xaml::Visibility::Visible);
                Dialog.IsPrimaryButtonEnabled(!inspect&&CpuGroupInventoryActionAvailable(Busy,Closed,InventoryFresh,MutationUnverified,
                    create?Processors.SelectedItems().Size()>0:Selected().has_value()));
                Dialog.PrimaryButtonText(inspect?std::wstring():create?Text(L"Create CPU group",L"创建 CPU 组"):remove?Text(L"Delete selected CPU group",L"删除所选 CPU 组"):Text(L"Apply group property",L"应用 CPU 组属性"));
                Action.IsEnabled(!Busy);Groups.IsEnabled(!Busy);Processors.IsEnabled(!Busy);Value.IsEnabled(!Busy);Refresh.IsEnabled(!Busy);
                Assign.IsEnabled(CpuGroupInventoryActionAvailable(Busy,Closed,InventoryFresh,MutationUnverified,bool(Select)&&Selected().has_value()));Unassign.IsEnabled(CpuGroupUnassignAvailable(Busy,Closed,bool(Select)));
            }
            void Fill(Json inventory)
            {
                if(!inventory.is_object()||!inventory.value("Success",false)||!inventory.at("Groups").is_array()||inventory.at("Groups").size()>4096||
                    !inventory.at("Topology").at("LogicalProcessors").is_array()||inventory.at("Topology").at("LogicalProcessors").size()>65536)throw winrt::hresult_invalid_argument();
                auto old=Selected();std::string previous=old?old->at("GroupId").get<std::string>():std::string();Inventory=std::move(inventory);
                Groups.Items().Clear();int selected=-1,index=0;
                for(auto const& group:Inventory.at("Groups"))
                {
                    auto id=CanonicalNativeCheckpointId(group.at("GroupId").get<std::string>());Controls::ComboBoxItem item;
                    auto count=group.at("Affinity").at("LogicalProcessorCount").get<std::uint32_t>();std::optional<std::uint32_t> capacity;
                    for(auto const& property:group.at("GroupProperties"))if(property.at("PropertyCode").get<std::uint32_t>()==0x10000)capacity=property.at("PropertyValue").get<std::uint32_t>();
                    auto label=std::wstring(winrt::to_hstring(id).c_str())+L" · "+std::to_wstring(count)+Text(L" logical processors",L" 个逻辑处理器");
                    if(capacity)label+=L" · "+std::to_wstring(static_cast<double>(*capacity)*100.0/65536.0)+L"%";
                    item.Content(winrt::box_value(label));Groups.Items().Append(item);if(id==previous)selected=index;++index;
                }
                Groups.SelectedIndex(selected>=0?selected:Groups.Items().Size()?0:-1);Processors.Items().Clear();std::set<std::uint32_t> seen;
                for(auto const& processor:Inventory.at("Topology").at("LogicalProcessors"))
                {
                    auto lp=processor.at("LpIndex").get<std::uint32_t>();if(!seen.emplace(lp).second)throw winrt::hresult_invalid_argument();Controls::ListViewItem item;
                    auto ordinal=[&](char const* key,std::uint32_t maximum)
                    {
                        auto observed=HostCpuTopologyObservation::ReadOrdinal(processor,key,maximum);
                        return observed?std::to_wstring(*observed):Text(L"not reported",L"未报告");
                    };
                    item.Content(winrt::box_value(Text(L"Host logical processor ",L"宿主逻辑处理器 ")+std::to_wstring(lp)+
                        Text(L" · NUMA ",L" · NUMA ")+ordinal("NodeNumber",255)+
                        Text(L" · package ",L" · 封装 ")+ordinal("PackageId",UINT32_MAX)+
                        Text(L" · core ",L" · 核心 ")+ordinal("CoreId",UINT32_MAX)));
                    item.Tag(winrt::box_value(lp));Processors.Items().Append(item);
                }
                Summary.Text(Text(L"Host CPU groups: ",L"宿主 CPU 组：")+std::to_wstring(Inventory.at("Groups").size())+Text(L". Select processors to create a group; select a group to adjust its properties.",L"。选择逻辑处理器以创建组，或选择已有组来修改属性。"));Form();
            }
            winrt::Windows::Foundation::IAsyncAction Run(bool refresh)
            {
                if(Busy||Closed||(!refresh&&!Dialog.IsPrimaryButtonEnabled()))co_return;
                Busy=true;InventoryFresh=false;Form();auto ui=winrt::apartment_context();winrt::hstring failure;bool accepted=false;
                try
                {
                    auto action=refresh?std::string("CpuGroupInventory"):Operation();Json request={{"Action",action}};
                    if(action=="CpuGroupCreate")
                    {request["Processors"]=Json::array();for(auto const& item:Processors.SelectedItems())request["Processors"].push_back(winrt::unbox_value<std::uint32_t>(item.as<Controls::ListViewItem>().Tag()));}
                    else if(!refresh)
                    {
                        auto group=Selected();if(!group)throw winrt::hresult_invalid_argument();request["GroupId"]=group->at("GroupId");request["ExpectedGroup"]=*group;
                        if(action!="CpuGroupDelete")
                        {
                            auto text=Value.Text();if(text.empty())throw winrt::hresult_invalid_argument();std::uint32_t number=0;
                            for(auto ch:text){if(ch<L'0'||ch>L'9'||number>(UINT32_MAX-static_cast<unsigned>(ch-L'0'))/10)throw winrt::hresult_invalid_argument();number=number*10+static_cast<unsigned>(ch-L'0');}
                            request["Value"]=number;
                        }
                    }
                    co_await winrt::resume_background();auto result=Execute(request);
                    if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"The host CPU group operation failed.");
                    accepted=!refresh&&result.value("MutationAccepted",false);
                    auto inventory=refresh?result:Execute({{"Action","CpuGroupInventory"}});co_await ui;
                    if(!Closed)
                    {
                        MutationUnverified=!refresh&&!result.value("ReadbackVerified",false);Fill(std::move(inventory));InventoryFresh=true;
                        if(refresh)Result.Text(L"");
                        else Result.Text(result.value("ReadbackVerified",false)?Text(L"HCS accepted the change; host state was refreshed.",L"HCS 已接受变更，并刷新宿主状态。"):
                            Text(L"HCS accepted the change, but its immediate readback was unavailable. Inspect the refreshed state before another modification.",L"HCS 已接受变更，但即时回读不可用。再次修改前请检查刷新后的状态。"));
                    }
                }
                catch(winrt::hresult_error const& error){failure=error.message();}catch(std::exception const& error){failure=winrt::to_hstring(error.what());}catch(...){failure=winrt::hresult_error(winrt::to_hresult()).message();}
                co_await ui;Busy=false;if(!Closed)
                {
                    if(!failure.empty())
                    {
                        if(accepted){MutationUnverified=true;Result.Text(Text(L"HCS accepted the modification, but refreshing host state failed. Refresh and review before making another change.\n",L"HCS 已接受修改，但刷新宿主状态失败。再次修改前请刷新并审查。\n")+std::wstring(failure.c_str()));}
                        else Result.Text(failure);
                    }
                    if(!InventoryFresh)
                        Summary.Text(Text(L"Last known inventory. Refresh before using a listed CPU group.",
                            L"当前显示的是上次清单。使用所列 CPU 组前请先刷新。"));
                    Form();
                }
            }
        };
        auto state=std::make_shared<State>();state->Execute=std::move(execute);state->Select=std::move(selectForVm);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;std::weak_ptr<State> weak=state;
        state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(state->Text(L"Host CPU groups",L"宿主 CPU 组")));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,L"HostCpuGroupManager");
        for(auto const& item:{std::pair{L"CpuGroupInspectTopology",state->Text(L"Inspect host processor topology",L"查看宿主处理器拓扑")},
            {L"CpuGroupCreate",state->Text(L"Create group",L"创建 CPU 组")},{L"CpuGroupCapacity",state->Text(L"Set CPU capacity (0–65536)",L"设置 CPU 容量（0–65536）")},
            {L"CpuGroupPriority",state->Text(L"Set scheduling priority",L"设置调度优先级")},{L"CpuGroupIdleReserve",state->Text(L"Set idle processor reserve",L"设置空闲逻辑处理器预留")},{L"CpuGroupDelete",state->Text(L"Delete group",L"删除 CPU 组")}})
        {Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(item.first));choice.Content(winrt::box_value(item.second));state->Action.Items().Append(choice);}
        state->Action.SelectedIndex(0);state->Groups.Header(winrt::box_value(state->Text(L"Existing CPU groups",L"已有 CPU 组")));state->Value.Header(winrt::box_value(state->Text(L"Property value",L"属性值")));state->Value.Text(L"65536");state->Value.MaxLength(10);
        state->Processors.SelectionMode(Controls::ListViewSelectionMode::None);state->Processors.MaxHeight(240);state->Refresh.Content(winrt::box_value(state->Text(L"Refresh host groups and processors",L"刷新宿主 CPU 组和逻辑处理器")));
        state->Assign.Content(winrt::box_value(state->Text(L"Use selected group for this VM",L"为此虚拟机使用所选 CPU 组")));state->Unassign.Content(winrt::box_value(state->Text(L"Use default CPU group for this VM",L"为此虚拟机使用默认 CPU 组")));
        state->Assign.Visibility(state->Select?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);state->Unassign.Visibility(state->Assign.Visibility());
        Controls::StackPanel content;content.Spacing(10);content.MinWidth(380);content.MaxWidth(700);Controls::TextBlock note;
        note.Text(state->Text(L"CPU groups share host processor resources across VMs. Creating, changing or deleting a group affects the host. This topology is for the host, not the VM. Saving a VM group requests it at the next full startup; this does not verify the VM's effective assignment.",
            L"CPU 组在虚拟机之间共享宿主处理器资源。创建、修改或删除组会影响宿主。这里的拓扑来自宿主，不是虚拟机的拓扑。保存所选组只会请求在下次完全启动时使用该组，不代表已核实实际分配。"));
        for(auto const& text:{note,state->Summary,state->Result})text.TextWrapping(Xaml::TextWrapping::Wrap);
        content.Children().Append(note);content.Children().Append(state->Summary);content.Children().Append(state->Groups);content.Children().Append(state->Assign);content.Children().Append(state->Unassign);
        content.Children().Append(state->Action);content.Children().Append(state->Processors);content.Children().Append(state->Value);content.Children().Append(state->Refresh);content.Children().Append(state->Result);
        Controls::ScrollViewer scroll;scroll.MaxHeight(680);scroll.Content(content);state->Dialog.Content(scroll);
        state->Action.SelectionChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Form();});state->Groups.SelectionChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Form();});
        state->Processors.SelectionChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Form();});state->Refresh.Click([weak](auto const&,auto const&)->winrt::fire_and_forget{if(auto current=weak.lock())co_await current->Run(true);});
        state->Assign.Click([weak](auto const&,auto const&){if(auto current=weak.lock();current&&CpuGroupInventoryActionAvailable(current->Busy,current->Closed,
            current->InventoryFresh,current->MutationUnverified,bool(current->Select)))if(auto group=current->Selected())
        {current->Select(group->at("GroupId").get<std::string>());current->Result.Text(current->Text(L"CPU group selected. Save settings to request it at the next full VM startup.",L"已选择 CPU 组。保存设置后将在下次完全启动时请求使用该组。"));}});
        state->Unassign.Click([weak](auto const&,auto const&){if(auto current=weak.lock();current&&CpuGroupUnassignAvailable(current->Busy,current->Closed,bool(current->Select))){current->Select({});current->Result.Text(current->Text(L"No custom CPU group selected. Save settings to remove the request at the next full startup.",L"已取消自定义 CPU 组。保存设置后，下次完全启动时不再请求自定义组。"));}});
        state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {args.Cancel(true);auto deferral=args.GetDeferral();if(auto current=weak.lock())co_await current->Run(false);deferral.Complete();});
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto current=weak.lock()){current->Closed=true;current->Dialog.Hide();}});
        co_await state->Run(true);if(!state->Closed&&anchor.IsLoaded())co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
