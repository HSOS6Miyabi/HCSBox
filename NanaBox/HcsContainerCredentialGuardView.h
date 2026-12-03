// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCredentialGuardService.h"
#include "HcsHostedContainerStart.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowContainerCredentialGuardManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    using namespace ContainerCCG;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;
        C::ComboBox Actions,Credentials,Containers,Consumers;
        C::TextBox Id;C::PasswordBox Spec;C::TextBlock Status;C::Button Run;
        Snapshot Data;bool Busy=false,Closed=false,Ready=false;
        void EnableInputs(bool enabled)
        {
            for(auto const& child:Panel.Children())
                if(auto control=child.try_as<C::Control>())control.IsEnabled(enabled);
        }
        void Render()
        {
            Credentials.Items().Clear();Containers.Items().Clear();Consumers.Items().Clear();
            for(auto const& r:Data.Credentials.Rows)
            {
                C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.Id+" | "+Wire(r.Link)+" | "+
                    (r.SecretRetirementPending?"Secret cleanup pending":r.State==Phase::Active?"Active":"Needs reconciliation"))));Credentials.Items().Append(item);
            }
            for(auto const& r:Data.Containers)
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.Selection.Id+" | "+r.Phase)));Containers.Items().Append(item);}
            for(auto const& r:Data.Consumers)
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(r.ContainerId+" | "+r.CcgId+" | "+r.Phase)));Consumers.Items().Append(item);}
            if(!Data.Credentials.Rows.empty())Credentials.SelectedIndex(0);
            if(!Data.Containers.empty())Containers.SelectedIndex(0);
            if(!Data.Consumers.empty())Consumers.SelectedIndex(0);
            Ready=Data.Credentials.NativeInventoryVerified&&Data.Credentials.Capability==Support::Available;
            if(Ready)Status.Text(L"Inventory verified. Credential values are hidden. Process-isolated containers use Local RPC.");
            else switch(Data.Credentials.Capability)
            {
                case Support::MissingApi:Status.Text(L"Required HCS APIs are missing on this host. Native instance presence is unknown.");break;
                case Support::UnsupportedProperty:Status.Text(L"This host does not support the HCS Container Credential Guard property. Native instance presence is unknown.");break;
                case Support::AccessDenied:Status.Text(L"Access to Container Credential Guard was denied. Native instance presence is unknown.");break;
                default:Status.Text(L"Container Credential Guard support is unverified. Native instance presence is unknown.");break;
            }
        }
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);
    C::TextBlock explanation;explanation.Text(L"Provides domain credentials to Windows containers through the Host Compute Service. This does not configure guest Windows Credential Guard or VBS.");
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(explanation);
    for(auto label:{L"Refresh inventory",L"Add Local RPC credential",L"Remove selected credential",L"Create selected container with credential",L"Release exited consumer",
        L"Start selected container",L"Stop selected container",L"Terminate selected container",L"Delete selected container registration",L"Reconcile observed consumer",
        L"Inspect credential operation",L"Reconcile credential operation"})
    {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::hstring(label)));state->Actions.Items().Append(item);}
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Id.Header(winrt::box_value(L"New instance ID"));state->Panel.Children().Append(state->Id);
    state->Spec.Header(winrt::box_value(L"Credential specification JSON (private)"));state->Panel.Children().Append(state->Spec);
    state->Credentials.Header(winrt::box_value(L"Owned credentials"));state->Panel.Children().Append(state->Credentials);
    state->Containers.Header(winrt::box_value(L"Owned container"));state->Panel.Children().Append(state->Containers);
    state->Consumers.Header(winrt::box_value(L"Retained consumers"));state->Panel.Children().Append(state->Consumers);
    state->Run.Content(winrt::box_value(L"Apply selected action"));state->Panel.Children().Append(state->Run);
    state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    state->Dialog.Title(winrt::box_value(L"Container Credential Guard"));state->Dialog.Content(state->Panel);
    state->Dialog.CloseButtonText(L"Close");state->Dialog.XamlRoot(anchor.XamlRoot());
    std::weak_ptr<State> weak=state;
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto state=weak.lock();if(!state)co_return;
        if(state->Busy||state->Closed)co_return;
        auto action=state->Actions.SelectedIndex();auto ccg=state->Credentials.SelectedIndex();
        auto container=state->Containers.SelectedIndex(),consumer=state->Consumers.SelectedIndex();
        auto id=winrt::to_string(state->Id.Text());
        Secret spec(winrt::to_string(state->Spec.Password()));state->Spec.Password(L"");
        auto data=state->Data;
        if(action!=0&&action<10&&!state->Ready){state->Status.Text(L"Refresh and verify native support before applying an action.");co_return;}
        state->Busy=true;state->EnableInputs(false);winrt::apartment_context ui;
        // Capture exact identity/epoch/revision from Data before confirmation.
        // The existing modern flyout defaults to Cancel and suppresses Enter.
        if(action==2||action==7||action==8)
        {
            std::string target;winrt::hstring label;
            if(action==2&&ccg>=0&&static_cast<std::size_t>(ccg)<data.Credentials.Rows.size())
            {
                auto const& row=data.Credentials.Rows.at(ccg);label=L"Remove credential instance";
                target=row.Id+"\nEpoch: "+row.Epoch+"\nCatalog revision: "+std::to_string(data.Credentials.Revision);
            }
            else if(action!=2&&container>=0&&static_cast<std::size_t>(container)<data.Containers.size())
            {
                auto const& selection=data.Containers.at(container).Selection;label=action==7?L"Terminate container":L"Delete container registration";
                target=selection.Id+"\nEpoch: "+selection.Epoch+"\nCatalog revision: "+std::to_string(selection.Revision);
            }
            bool approved=false;
            if(!target.empty())try{approved=co_await ::NanaBox::ConfirmCheckpointAction(state->Run,winrt::to_hstring(target),label,true);}catch(...){}
            if(!approved||state->Closed)
            {
                state->Busy=false;if(!state->Closed){state->EnableInputs(true);state->Status.Text(L"Action cancelled. No request was submitted.");}co_return;
            }
        }
        bool success=false;std::string notice;
        co_await winrt::resume_background();
        try
        {
            if(action==1)
            {if(!state->Ready)throw std::runtime_error("Refresh first");AddInput add{id,Transport::Lrpc,std::move(spec)};
                auto result=ExecuteOwned({Action::Add,data.Credentials.Revision,id,{}},&add);
                auto row=std::find_if(result.Rows.begin(),result.Rows.end(),[&](auto const& r){return r.Id==id&&r.State==Phase::Active;});
                if(row==result.Rows.end())throw std::runtime_error("Credential add unverified");}
            else if(action==2)
            {if(ccg<0)throw std::runtime_error("Select credential");auto const& row=data.Credentials.Rows.at(ccg);auto result=ExecuteOwned(RemoveSelection(data.Credentials,row));
                auto retained=std::find_if(result.Rows.begin(),result.Rows.end(),[&](auto const& r){return r.Id==row.Id;});
                if(retained!=result.Rows.end()&&!retained->SecretRetirementPending)throw std::runtime_error("Credential removal unverified");
                notice=result.Notice;}
            else if(action==3)
            {if(ccg<0||container<0)throw std::runtime_error("Select resources");auto const& row=data.Credentials.Rows.at(ccg);
                auto result=CreateOwnedContainer(data.Containers.at(container).Selection,data.Credentials.Revision,row.Id,row.Epoch);
                if(!result.value("Success",false))throw std::runtime_error("Container creation unverified");}
            else if(action==4)
            {if(consumer<0||container<0)throw std::runtime_error("Select resources");ReleaseExitedConsumer(data.Consumers.at(consumer).Lease,data.Containers.at(container).Selection);}
            else if(action>=5&&action<=8)
            {
                if(container<0)throw std::runtime_error("Select container");
                auto operation=action==5?OwnedContainerAction::Start:action==6?OwnedContainerAction::Stop:action==7?OwnedContainerAction::Terminate:OwnedContainerAction::Delete;
                auto const& selected=data.Containers.at(container);
                if(action==5&&selected.Hosted)
                {
                    auto result=::NanaBox::HostedSystems::StartHostedContainer(selected.Selection.Id,selected.Selection.Epoch,selected.Selection.Revision);
                    if(!result.value("Success",false))throw std::runtime_error("Hosted container start is not verified");
                }
                else ControlOwnedContainer(selected.Selection,operation);
            }
            else if(action==9)
            {if(consumer<0||container<0)throw std::runtime_error("Select resources");ReconcileObservedConsumer(data.Consumers.at(consumer).Lease,data.Containers.at(container).Selection);}
            else if(action==10||action==11)
            {
                if(ccg<0)throw std::runtime_error("Select credential");auto const& row=data.Credentials.Rows.at(ccg);
                auto result=ExecuteOwned({action==10?Action::Inspect:Action::Reconcile,data.Credentials.Revision,row.Id,row.Epoch});
                notice=result.Notice;
            }
            else if(action!=0)throw std::runtime_error("Invalid action");
            auto updated=ReadOwnedSnapshot();
            co_await ui;if(!state->Closed){state->Data=std::move(updated);state->Render();if(!notice.empty())state->Status.Text(winrt::to_hstring(notice));}success=true;
        }
        catch(...){ /* errors deliberately have no native/secret payload */ }
        co_await ui;
        if(!state->Closed)
        {
            if(!success){state->Ready=false;state->Status.Text(L"The action could not be verified. Refresh inventory and inspect retained ownership before retrying.");}
            state->EnableInputs(true);
        }
        state->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& args){if(auto state=weak.lock())if(state->Busy)args.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto state=weak.lock()){state->Closed=true;state->Spec.Password(L"");}});
    apply();co_await state->Dialog.ShowAsync();
}
}
