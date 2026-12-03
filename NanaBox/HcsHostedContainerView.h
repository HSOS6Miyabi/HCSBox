// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerManagement.h"
#include "HcsHostedContainerStart.h"
#include "WcowSandboxManagement.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox::HostedSystems
{
struct ParentChoice {std::string Name,NamespaceId;Selection Parent;};
struct SandboxChoice {std::string Id;std::vector<std::string> Layers;};
struct HostedView
{
    std::uint64_t Revision=0;
    std::vector<ParentChoice> Parents;
    std::vector<SandboxChoice> Sandboxes;
    std::vector<Json> Containers;
    unsigned UnavailableParents=0;
    unsigned UnsupportedParents=0;
};
inline HostedView ReadHostedView()
{
    HostedView view;
    auto inventory=HcsContainers::Execute({{"Version",1},{"Action","HcsContainerList"}}).at("Catalog");
    view.Revision=HcsLayers::Unsigned(inventory.at("Revision"));
    for(auto const& item:inventory.at("Containers"))
        if(item.at("Phase")!="Deleted"&&HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration")).IsHosted())view.Containers.push_back(item);
    auto sandboxes=WcowSandbox::Execute({{"Version",1},{"Action","WcowSandboxList"}});
    for(auto const& row:sandboxes.at("Items"))if(row.at("Phase")=="Ready"&&row.at("Pending").is_null()&&row.at("References").empty())
        view.Sandboxes.push_back({row.at("Id"),row.at("Parents").get<std::vector<std::string>>()});
    auto machines=ExecuteRuntimeServiceAction({{"Action","List"}});
    for(auto const& machine:machines.at("Machines"))
    {
        try
        {
            auto live=ExecuteRuntimeServiceAction({{"Action","GuestRuntimeStatus"},{"Id",machine.at("Id")}});
            Selection selected{HcsContainers::Id(machine.at("Id")),live.at("Instance")};
            auto response=ExecuteRuntimeServiceAction({{"Action","HcsHostedParentResolve"},{"Selection",selected.Describe()}});
            auto parent=ParentIdentity::ReadProtected(response.at("Parent"));
            HcsLayers::Store store;ParentLease lease(parent,[&](){
                return ParentIdentity::ReadProtected(ExecuteRuntimeServiceAction({{"Action","HcsHostedParentResolve"},{"Selection",selected.Describe()}}).at("Parent"));});
            WcowGcsCapability::NativeEffects gcs(lease,[&](){return ReadParentCreation(store,parent);});
            (void)WcowGcsCapability::Admit(gcs);
            view.Parents.push_back({machine.at("Name"),parent.NamespaceId,std::move(selected)});
        }
        catch(winrt::hresult_error const& error)
        {
            ++view.UnavailableParents;auto code=error.code();
            if(code==E_NOTIMPL||code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)||code==HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND))++view.UnsupportedParents;
        }
        catch(...){++view.UnavailableParents;}
    }
    return view;
}
inline winrt::Windows::Foundation::IAsyncAction ShowHostedContainers(winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;C::ComboBox Actions,Parents,Sandboxes,Containers;
        C::TextBox Memory;C::TextBlock Status;C::Button Run;HostedView Data;bool Busy=false,Closed=false;
        static void Add(C::ComboBox const& box,std::string const& label)
        {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(label)));box.Items().Append(item);}
        void Render()
        {
            Parents.Items().Clear();Sandboxes.Items().Clear();Containers.Items().Clear();
            for(auto const& p:Data.Parents)Add(Parents,p.Name+" | "+p.Parent.ManagedId);
            for(auto const& s:Data.Sandboxes)Add(Sandboxes,s.Id+" | "+std::to_string(s.Layers.size())+" immutable layers");
            for(auto const& c:Data.Containers)Add(Containers,c.at("Id").get<std::string>()+" | "+c.at("Phase").get<std::string>());
            if(!Data.Parents.empty())Parents.SelectedIndex(0);if(!Data.Sandboxes.empty())Sandboxes.SelectedIndex(0);if(!Data.Containers.empty())Containers.SelectedIndex(0);
            Status.Text(winrt::to_hstring(std::to_string(Data.Parents.size())+" owned WCOW parents available; "+std::to_string(Data.UnavailableParents)+" unavailable ("+
                std::to_string(Data.UnsupportedParents)+" unsupported by required host APIs). Refresh after parent restart."));
        }
        void Enable(bool value){for(auto const& child:Panel.Children())if(auto control=child.try_as<C::Control>())control.IsEnabled(value);}
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);state->Panel.MinWidth(440);
    C::TextBlock note;note.Text(L"Hosted Windows containers use a running owned WCOW utility VM and a prepared WCOW sandbox. Stop dependent containers before changing their parent VM. Registrations remain available; explicitly rebind an inactive container after its original parent restarts.");
    note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(note);
    for(auto name:{"Refresh","Register hosted container","Create selected container","Start selected container","Stop selected container","Terminate selected container","Delete selected registration","Recover retained operation","Rebind inactive container to selected parent instance"})State::Add(state->Actions,name);
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Parents.Header(winrt::box_value(L"Owned parent VM (verified inbox guest connection)"));state->Panel.Children().Append(state->Parents);
    state->Sandboxes.Header(winrt::box_value(L"Prepared unoccupied WCOW sandbox"));state->Panel.Children().Append(state->Sandboxes);
    state->Memory.Header(winrt::box_value(L"Container memory (MiB)"));state->Memory.Text(L"1024");state->Panel.Children().Append(state->Memory);
    state->Containers.Header(winrt::box_value(L"Owned hosted container"));state->Panel.Children().Append(state->Containers);
    state->Run.Content(winrt::box_value(L"Apply selected action"));state->Panel.Children().Append(state->Run);
    state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    C::ScrollViewer scroll;scroll.Content(state->Panel);state->Dialog.Content(scroll);state->Dialog.Title(winrt::box_value(L"Hosted Windows containers"));
    state->Dialog.CloseButtonText(L"Close");state->Dialog.XamlRoot(anchor.XamlRoot());std::weak_ptr<State> weak=state;
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto s=weak.lock();if(!s||s->Busy||s->Closed)co_return;auto action=s->Actions.SelectedIndex();auto data=s->Data;Json request;
        try
        {
            if(action==1)
            {
                if(s->Parents.SelectedIndex()<0||s->Sandboxes.SelectedIndex()<0)throw winrt::hresult_invalid_argument();
                auto const& parent=data.Parents.at(s->Parents.SelectedIndex());auto const& sandbox=data.Sandboxes.at(s->Sandboxes.SelectedIndex());
                auto text=winrt::to_string(s->Memory.Text());std::uint64_t memory=0;if(text.empty())throw winrt::hresult_invalid_argument();
                for(auto c:text){if(c<'0'||c>'9'||memory>1048576)throw winrt::hresult_invalid_argument();memory=memory*10+c-'0';}
                HcsContainers::HcsContainerConfiguration config;config.Execution=HcsContainers::ContainerExecution::Hosted;
                config.NamespaceId=parent.NamespaceId;config.SandboxId=sandbox.Id;config.LayerIds=sandbox.Layers;config.Hosting=parent.Parent;config.MemoryMB=memory;
                auto canonical=HcsContainers::HcsContainerConfiguration::Parse(config.Describe()).Describe();
                request={{"Version",1},{"Action","HcsContainerRegister"},{"ExpectedRevision",data.Revision},{"Configuration",canonical},{"Confirmed",true}};
            }
            else if(action==8)
            {
                if(s->Containers.SelectedIndex()<0||s->Parents.SelectedIndex()<0)throw winrt::hresult_invalid_argument();
                auto const& item=data.Containers.at(s->Containers.SelectedIndex());auto const& parent=data.Parents.at(s->Parents.SelectedIndex());
                auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
                if(!config.Hosting||config.Hosting->ManagedId!=parent.Parent.ManagedId)throw winrt::hresult_access_denied();
                request={{"Version",1},{"Action","HcsContainerRebindParent"},{"Id",item.at("Id")},{"ExpectedEpoch",item.at("Epoch")},
                    {"ExpectedRevision",data.Revision},{"Parent",parent.Parent.Describe()},{"Confirmed",true}};
            }
            else if(action>=2&&action<=7)
            {
                if(s->Containers.SelectedIndex()<0)throw winrt::hresult_invalid_argument();auto const& item=data.Containers.at(s->Containers.SelectedIndex());
                char const* names[]={"HcsContainerCreate","HcsContainerStart","HcsContainerStop","HcsContainerTerminate","HcsContainerDelete","HcsContainerRecover"};
                request={{"Version",1},{"Action",names[action-2]},{"Id",item.at("Id")},{"ExpectedEpoch",item.at("Epoch")},{"ExpectedRevision",data.Revision},{"Confirmed",true}};
                if(action==7){if(item.at("Journal").empty())throw winrt::hresult_invalid_argument();request["ExpectedOperationId"]=item.at("Journal").back().at("OperationId");}
            }
            else if(action!=0)throw winrt::hresult_invalid_argument();
        }
        catch(...){s->Status.Text(L"Select an available parent, sandbox or container and review the memory value.");co_return;}
        s->Busy=true;s->Enable(false);winrt::apartment_context ui;
        if(action)
        {
            auto description="Apply "+request.at("Action").get<std::string>()+" at catalog revision "+std::to_string(data.Revision);
            if(request.contains("Id"))description+="\nContainer: "+request.at("Id").get<std::string>();
            if(action==8)description+="\nOriginal managed parent: "+request.at("Parent").at("ManagedId").get<std::string>()+
                "\nNew runtime: "+request.at("Parent").at("ExpectedInstance").at("RuntimeId").get<std::string>();
            if(action==1)description+="\nParent: "+request.at("Configuration").at("Storage").at("Parent").at("ManagedId").get<std::string>()+
                "\nSandbox: "+request.at("Configuration").at("Storage").at("SandboxId").get<std::string>();
            bool approved=false;try{approved=co_await ::NanaBox::ConfirmCheckpointAction(s->Run,
                winrt::to_hstring(description),L"Apply hosted container action",action==5||action==6);}catch(...){}
            if(!approved){s->Busy=false;s->Enable(true);co_return;}
        }
        co_await winrt::resume_background();bool success=true;std::optional<HostedView> refreshed;
        try
        {
            if(action==3)success=StartHostedContainer(request.at("Id"),request.at("ExpectedEpoch"),HcsLayers::Unsigned(request.at("ExpectedRevision"))).value("Success",false);
            else if(action)success=HcsContainers::Execute(request).value("Success",false);
        }
        catch(...){success=false;}
        try{refreshed=ReadHostedView();}catch(...){success=false;}
        co_await ui;if(!s->Closed){if(refreshed){s->Data=std::move(*refreshed);s->Render();}if(!success)s->Status.Text(L"The action is not fully verified. Inspect the retained operation and explicitly recover before retrying.");s->Enable(true);}s->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& e){if(auto s=weak.lock())if(s->Busy)e.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto s=weak.lock())s->Closed=true;});apply();co_await state->Dialog.ShowAsync();
}
}
