// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerOptionsManagement.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowManagedContainerOptions(winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    using namespace ::NanaBox::ContainerOptions;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;C::ComboBox Actions,Containers,Scopes,Writable,CpuModeBox,Network,Socket;
        C::TextBox Memory,CpuValue,Dns,Services;C::CheckBox Unqualified,PowerShell;C::TextBlock Status,Endpoints;C::Button Run;
        ::NanaBox::ContainerOptions::View Data;bool Busy=false,Closed=false,Ready=false;
        static bool Checked(C::CheckBox const& box){auto value=box.IsChecked();return value&&value.Value();}
        static std::uint32_t Decimal(winrt::hstring const& text,std::uint32_t limit)
        {
            auto value=winrt::to_string(text);Require(!value.empty(),"Enter an integer");std::uint64_t result=0;
            for(auto c:value){Require(c>='0'&&c<='9',"Enter decimal digits");result=result*10+static_cast<unsigned>(c-'0');Require(result<=limit,"Integer exceeds its bound");}
            return static_cast<std::uint32_t>(result);
        }
        static std::vector<std::string> List(winrt::hstring const& value)
        {
            auto text=winrt::to_string(value);Require(text.size()<=16384,"Input list too long");std::vector<std::string> result;std::size_t start=0;
            while(start<text.size())
            {
                auto end=text.find_first_of(",\r\n",start);if(end==text.npos)end=text.size();auto item=text.substr(start,end-start);
                auto first=item.find_first_not_of(" \t"),last=item.find_last_not_of(" \t");if(first!=item.npos)result.push_back(item.substr(first,last-first+1));start=end+1;
            }
            Require(result.size()<=32,"Too many list entries");return result;
        }
        static std::string Join(std::vector<std::string> const& list)
        {std::string result;for(auto const& item:list){if(!result.empty())result+=", ";result+=item;}return result;}
        void Enable(bool enabled)
        {
            for(auto const& child:Panel.Children())if(auto control=child.try_as<C::Control>())control.IsEnabled(enabled);
            CpuValue.IsEnabled(enabled&&CpuModeBox.SelectedIndex()>0);Dns.IsEnabled(enabled&&Network.SelectedIndex()>0);Unqualified.IsEnabled(enabled&&Network.SelectedIndex()>0);
            Services.IsEnabled(enabled&&Socket.SelectedIndex()>0);PowerShell.IsEnabled(enabled&&Socket.SelectedIndex()==2);
        }
        void Add(C::ComboBox const& box,std::string const& text){C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(text)));box.Items().Append(item);}
        void NetworkDescription()
        {
            auto selected=Network.SelectedIndex();Endpoints.Text(selected>0?winrt::to_hstring("Complete owned endpoint membership: "+Join(Data.Networks.at(selected-1).Endpoints)):
                selected==0?L"No HCN namespace or endpoint is selected.":L"The configured network is unavailable; refresh or explicitly select another configuration.");
        }
        Options Form()const
        {
            Options result;auto mode=CpuModeBox.SelectedIndex();Require(mode>=0&&mode<=3,"Select a CPU mode");result.Cpu.Mode=static_cast<::NanaBox::ContainerOptions::CpuMode>(mode);
            result.Cpu.Value=mode?Decimal(CpuValue.Text(),65535):0;
            auto network=Network.SelectedIndex();Require(network>=0,"Configured networking is unavailable; select explicitly");
            if(network>0){auto const& row=Data.Networks.at(network-1);result.Network=Networking{row.Id,row.Endpoints,List(Dns.Text()),Checked(Unqualified)};}
            auto socket=Socket.SelectedIndex();Require(socket>=0&&socket<=2,"Select a socket access profile");
            if(socket)result.Socket=HvSocket{socket==1?SocketAcl::SystemOnly:SocketAcl::AdministratorsAndSystem,List(Services.Text()),Checked(PowerShell)};
            Validate(result);return result;
        }
        void LoadOptions()
        {
            auto index=Containers.SelectedIndex();if(index<0)return;auto const& value=Data.Containers.at(index).Configuration.Options;
            CpuModeBox.SelectedIndex(static_cast<int>(value.Cpu.Mode));CpuValue.Text(winrt::to_hstring(std::to_string(value.Cpu.Value)));
            Network.SelectedIndex(0);Dns.Text(L"");Unqualified.IsChecked(false);
            if(value.Network)
            {
                Network.SelectedIndex(-1);for(std::size_t i=0;i<Data.Networks.size();++i)if(Data.Networks[i].Id==Guid(value.Network->NamespaceId))Network.SelectedIndex(static_cast<int>(i+1));
                Dns.Text(winrt::to_hstring(Join(value.Network->DnsSearchList)));Unqualified.IsChecked(value.Network->AllowUnqualifiedDnsQuery);
            }
            Socket.SelectedIndex(0);Services.Text(L"");PowerShell.IsChecked(false);
            if(value.Socket){Socket.SelectedIndex(value.Socket->Acl==SocketAcl::SystemOnly?1:2);Services.Text(winrt::to_hstring(Join(value.Socket->ServiceIds)));PowerShell.IsChecked(value.Socket->EnablePowerShellDirect);}
            NetworkDescription();
        }
        void Render()
        {
            Containers.Items().Clear();Scopes.Items().Clear();Writable.Items().Clear();Network.Items().Clear();
            for(auto const& row:Data.Containers)Add(Containers,row.Key.Id+" | "+row.Phase);
            for(auto const& row:Data.ComputeNamespaces)Add(Scopes,row.second+" | "+row.first);
            for(auto const& row:Data.WritableLayers)Add(Writable,row.Id+" | "+std::to_string(row.Parents.size())+" parent layers");
            Add(Network,"No networking configuration");for(auto const& row:Data.Networks)Add(Network,row.Id+" | "+std::to_string(row.Endpoints.size())+" owned endpoints"+(row.Occupied?" | existing consumer":""));
            if(!Data.Containers.empty())Containers.SelectedIndex(0);if(!Data.ComputeNamespaces.empty())Scopes.SelectedIndex(0);if(!Data.WritableLayers.empty())Writable.SelectedIndex(0);
            Network.SelectedIndex(0);LoadOptions();Ready=true;
            Status.Text(Data.Host.BasicQueryVerified&&Data.Host.Schema21&&Data.Host.ScopedApi?
                Data.HcnInventoryVerified?L"Native schema 2.1 verified. Select prepared owned resources; network selections reserve the complete namespace.":L"Schema 2.1 verified; HCN inventory is unavailable. Existing unavailable network selections remain blocked.":
                L"Native container option support is unverified or unavailable. No new option support is assumed from the OS version alone.");
        }
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);state->Panel.MinWidth(430);
    C::TextBlock explanation;explanation.Text(L"Manage process-isolated Windows containers. CPU maximum is in 1/100 percent; weight is relative. HCS compute namespaces and HCN network namespaces are separate resources. Socket access is limited to SYSTEM or SYSTEM and local administrators.");
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(explanation);
    for(auto label:{L"Refresh",L"Register prepared container",L"Apply options to selected inactive container",L"Create selected container",L"Start selected container",L"Stop selected container",L"Terminate selected container",L"Delete selected registration",L"Recover retained operation"})
        state->Add(state->Actions,winrt::to_string(label));
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Containers.Header(winrt::box_value(L"Owned container"));state->Panel.Children().Append(state->Containers);
    state->Scopes.Header(winrt::box_value(L"HCS compute namespace for registration"));state->Panel.Children().Append(state->Scopes);
    state->Writable.Header(winrt::box_value(L"Prepared writable layer (its immutable parents are retained)"));state->Panel.Children().Append(state->Writable);
    state->Memory.Header(winrt::box_value(L"Memory for registration (MiB)"));state->Memory.Text(L"1024");state->Panel.Children().Append(state->Memory);
    for(auto mode:{"Default","Count","Maximum","Weight"})state->Add(state->CpuModeBox,mode);
    state->CpuModeBox.Header(winrt::box_value(L"CPU limit mode (mutually exclusive)"));state->CpuModeBox.SelectedIndex(0);state->Panel.Children().Append(state->CpuModeBox);
    state->CpuValue.Header(winrt::box_value(L"CPU value (maximum/weight: 0–10000)"));state->CpuValue.Text(L"0");state->Panel.Children().Append(state->CpuValue);
    state->Network.Header(winrt::box_value(L"Owned HCN host namespace with prepared endpoints"));state->Panel.Children().Append(state->Network);state->Panel.Children().Append(state->Endpoints);
    state->Endpoints.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
    state->Dns.Header(winrt::box_value(L"DNS search suffixes, separated by commas"));state->Panel.Children().Append(state->Dns);
    state->Unqualified.Content(winrt::box_value(L"Allow unqualified DNS queries"));state->Panel.Children().Append(state->Unqualified);
    for(auto profile:{"No socket configuration","SYSTEM only","SYSTEM and local administrators"})state->Add(state->Socket,profile);
    state->Socket.Header(winrt::box_value(L"Hyper-V socket access"));state->Socket.SelectedIndex(0);state->Panel.Children().Append(state->Socket);
    state->Services.Header(winrt::box_value(L"Socket service GUIDs, separated by commas"));state->Panel.Children().Append(state->Services);
    state->PowerShell.Content(winrt::box_value(L"Enable PowerShell Direct with administrator access"));state->Panel.Children().Append(state->PowerShell);
    state->Run.Content(winrt::box_value(L"Apply selected action"));state->Panel.Children().Append(state->Run);state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    C::ScrollViewer scroll;scroll.MaxHeight(640);scroll.Content(state->Panel);state->Dialog.Content(scroll);state->Dialog.Title(winrt::box_value(L"Managed Windows containers"));
    state->Dialog.CloseButtonText(L"Close");state->Dialog.DefaultButton(C::ContentDialogButton::Close);state->Dialog.XamlRoot(anchor.XamlRoot());
    std::weak_ptr<State> weak=state;
    state->Containers.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock())if(!s->Busy)s->LoadOptions();});
    state->Network.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock()){s->NetworkDescription();s->Enable(!s->Busy);}});
    state->CpuModeBox.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock())s->Enable(!s->Busy);});
    state->Socket.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock()){if(s->Socket.SelectedIndex()!=2)s->PowerShell.IsChecked(false);s->Enable(!s->Busy);}});
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto s=weak.lock();if(!s||s->Closed||s->Busy)co_return;auto action=s->Actions.SelectedIndex();auto selected=s->Containers.SelectedIndex();auto snapshot=s->Data;
        Options options;std::string scope,writable;std::uint64_t memory=0;
        try
        {
            if(action){Require(s->Ready,"Refresh the view first");if(action==1||action==2)options=s->Form();
                if(action==1){Require(s->Scopes.SelectedIndex()>=0&&s->Writable.SelectedIndex()>=0,"Select prepared registration resources");scope=snapshot.ComputeNamespaces.at(s->Scopes.SelectedIndex()).first;writable=snapshot.WritableLayers.at(s->Writable.SelectedIndex()).Id;memory=State::Decimal(s->Memory.Text(),1048576);}
                else Require(selected>=0&&static_cast<std::size_t>(selected)<snapshot.Containers.size(),"Select an owned container");}
        }
        catch(...){s->Status.Text(L"Review the typed fields and refresh any unavailable resource selection.");co_return;}
        s->Busy=true;s->Enable(false);winrt::apartment_context ui;
        if(action)
        {
            auto description=action==1?"Register in compute namespace "+scope+" using writable layer "+writable:
                "Container: "+snapshot.Containers.at(selected).Key.Id+"\nEpoch: "+snapshot.Containers.at(selected).Key.Epoch;
            description+="\nCatalog revision: "+std::to_string(snapshot.Revision);bool approved=false;
            try{approved=co_await ::NanaBox::ConfirmCheckpointAction(s->Run,winrt::to_hstring(description),L"Apply selected container action",action==6||action==7);}catch(...){}
            if(!approved||s->Closed){s->Busy=false;if(!s->Closed){s->Enable(true);s->Status.Text(L"Action cancelled. No request was submitted.");}co_return;}
        }
        co_await winrt::resume_background();bool success=false;std::optional<::NanaBox::ContainerOptions::View> updated;
        try
        {
            if(action==1)::NanaBox::ContainerOptions::Register(snapshot,scope,writable,memory,options);
            else if(action==2)Configure(snapshot.Containers.at(selected).Key,options);
            else if(action>=3&&action<=8)Control(snapshot.Containers.at(selected),action==3?Lifecycle::Create:action==4?Lifecycle::Start:action==5?Lifecycle::Stop:action==6?Lifecycle::Terminate:action==7?Lifecycle::Delete:Lifecycle::Recover);
            else if(action!=0)throw std::runtime_error("Unknown container action");
            success=true;
        }
        catch(...){}
        try{updated=ReadView();}catch(...){}
        co_await ui;if(!s->Closed)
        {
            if(updated){s->Data=std::move(*updated);s->Render();}else s->Ready=false;
            if(!success||!updated)s->Status.Text(L"The action could not be fully verified. Refresh and explicitly recover retained ownership before retrying.");
            s->Enable(true);
        }
        s->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& e){if(auto s=weak.lock())if(s->Busy)e.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto s=weak.lock())s->Closed=true;});apply();co_await state->Dialog.ShowAsync();
}
}
