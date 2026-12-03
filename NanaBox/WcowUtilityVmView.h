// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerManagement.h"
#include "RuntimeService.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowWcowUtilityVmCreator(winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;C::ComboBox Layers,Scope;
        C::TextBox Name,Namespace,Memory,Processors;C::TextBlock Status;C::Button Refresh,Create;
        bool Busy=false,Closed=false;
        void Enable(bool value)
        {for(auto const& child:Panel.Children())if(auto control=child.try_as<C::Control>())control.IsEnabled(value);}
    };
    auto s=std::make_shared<State>();s->Panel.Spacing(8);
    C::TextBlock explanation;explanation.Text(L"Create a managed Windows utility VM for isolated Windows containers. Select an imported Windows container base layer with UtilityVM boot assets. The service owns a separate boot copy and scratch disk.");
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);s->Panel.Children().Append(explanation);
    s->Name.Header(winrt::box_value(L"Name"));s->Name.Text(L"Windows container host");s->Panel.Children().Append(s->Name);
    s->Layers.Header(winrt::box_value(L"Owned ready base layer"));s->Panel.Children().Append(s->Layers);
    s->Refresh.Content(winrt::box_value(L"Refresh base layers"));s->Panel.Children().Append(s->Refresh);
    s->Scope.Header(winrt::box_value(L"Naming scope"));
    for(auto label:{L"Global",L"Scoped"}){C::ComboBoxItem item;item.Content(winrt::box_value(winrt::hstring(label)));s->Scope.Items().Append(item);}
    s->Scope.SelectedIndex(0);s->Panel.Children().Append(s->Scope);
    s->Namespace.Header(winrt::box_value(L"Registered namespace ID (Scoped only)"));s->Panel.Children().Append(s->Namespace);
    s->Memory.Header(winrt::box_value(L"Memory (MB, even number)"));s->Memory.Text(L"1024");s->Panel.Children().Append(s->Memory);
    s->Processors.Header(winrt::box_value(L"Processors"));s->Processors.Text(L"2");s->Panel.Children().Append(s->Processors);
    s->Create.Content(winrt::box_value(L"Create managed utility VM"));s->Panel.Children().Append(s->Create);
    s->Status.Text(L"Refresh base layers before creating. Start the new host from the managed machine library.");
    s->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);s->Panel.Children().Append(s->Status);
    C::ScrollViewer scroll;scroll.Content(s->Panel);scroll.MaxHeight(620);
    s->Dialog.Title(winrt::box_value(L"Windows container host"));s->Dialog.Content(scroll);s->Dialog.CloseButtonText(L"Close");s->Dialog.XamlRoot(anchor.XamlRoot());
    s->Refresh.Click([s](auto const&,auto const&)->winrt::fire_and_forget
    {
        if(s->Busy||s->Closed)co_return;s->Busy=true;s->Enable(false);auto ui=winrt::apartment_context();
        nlohmann::json result;winrt::hresult_error error(S_OK);
        try{co_await winrt::resume_background();result=HcsLayers::Execute({{"Version",1},{"Action","HcsLayerList"}});}
        catch(...){error=Mile::WinRT::ToHResultError();}
        co_await ui;if(s->Closed)co_return;s->Layers.Items().Clear();
        if(FAILED(error.code()))s->Status.Text(error.message());
        else
        {
            for(auto const& row:result.at("Catalog").at("Layers"))if(row.at("Kind")=="ReadOnly"&&row.at("Phase")=="Ready")
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(row.at("Id").get<std::string>())));item.Tag(winrt::box_value(winrt::to_hstring(row.at("Id").get<std::string>())));s->Layers.Items().Append(item);}
            if(s->Layers.Items().Size())s->Layers.SelectedIndex(0);
            s->Status.Text(L"Only ready owned layers are listed. UtilityVM boot assets are verified when the worker starts.");
        }
        s->Busy=false;s->Enable(true);
    });
    s->Create.Click([s](auto const&,auto const&)->winrt::fire_and_forget
    {
        if(s->Busy||s->Closed)co_return;winrt::hresult_error error(S_OK);nlohmann::json request,result;
        try
        {
            if(s->Layers.SelectedIndex()<0)throw winrt::hresult_invalid_argument(L"Select an owned ready base layer.");
            auto number=[](winrt::hstring const& text)->std::uint64_t
            {auto value=winrt::to_string(text);if(value.empty()||value.size()>8||value.find_first_not_of("0123456789")!=value.npos)throw winrt::hresult_invalid_argument();return std::stoull(value);};
            nlohmann::json scope={{"Kind",s->Scope.SelectedIndex()==0?"Global":"Scoped"}};
            if(s->Scope.SelectedIndex()==1)scope["NamespaceId"]=winrt::to_string(s->Namespace.Text());
            request={{"Action","RegisterWcowUtilityVm"},{"Name",winrt::to_string(s->Name.Text())},{"Scope",scope},
                {"BaseLayerId",winrt::to_string(winrt::unbox_value<winrt::hstring>(s->Layers.SelectedItem().as<C::ComboBoxItem>().Tag()))},
                {"MemoryMB",number(s->Memory.Text())},{"ProcessorCount",number(s->Processors.Text())}};
        }
        catch(...){s->Status.Text(Mile::WinRT::ToHResultError().message());co_return;}
        s->Busy=true;s->Enable(false);auto ui=winrt::apartment_context();
        try{co_await winrt::resume_background();result=ExecuteRuntimeServiceAction(request);}
        catch(...){error=Mile::WinRT::ToHResultError();}
        co_await ui;if(s->Closed)co_return;s->Busy=false;s->Enable(true);
        if(FAILED(error.code()))s->Status.Text(error.message());
        else s->Status.Text(L"Registered. Refresh the library and start the new Windows container host.");
    });
    s->Dialog.Closing([s](auto const&,auto const& args){if(s->Busy)args.Cancel(true);});
    co_await s->Dialog.ShowAsync();s->Closed=true;
}
}
