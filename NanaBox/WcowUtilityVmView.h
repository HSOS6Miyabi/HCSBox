// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerManagement.h"
#include "RuntimeService.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>

namespace NanaBox
{
inline wchar_t const* WcowUtilityVmViewText(wchar_t const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
}
inline std::string WcowUtilityVmViewText(char const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? winrt::to_string(chinese) : std::string(english);
}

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
    C::TextBlock explanation;explanation.Text(WcowUtilityVmViewText(L"Create a managed Windows utility VM for isolated Windows containers. Select an imported Windows container base layer with UtilityVM boot assets. The service owns a separate boot copy and scratch disk.", L"为隔离的 Windows 容器创建受管 Windows 实用虚拟机。请选择包含 UtilityVM 启动资源的已导入 Windows 容器基础层。服务将管理独立的启动副本和临时磁盘。"));
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);s->Panel.Children().Append(explanation);
    s->Name.Header(winrt::box_value(WcowUtilityVmViewText(L"Name", L"名称")));s->Name.Text(WcowUtilityVmViewText(L"Windows container host", L"Windows 容器主机"));s->Panel.Children().Append(s->Name);
    s->Layers.Header(winrt::box_value(WcowUtilityVmViewText(L"Owned ready base layer", L"受管的就绪基础层")));s->Panel.Children().Append(s->Layers);
    s->Refresh.Content(winrt::box_value(WcowUtilityVmViewText(L"Refresh base layers", L"刷新基础层")));s->Panel.Children().Append(s->Refresh);
    s->Scope.Header(winrt::box_value(WcowUtilityVmViewText(L"Naming scope", L"命名作用域")));
    for(auto label:{WcowUtilityVmViewText(L"Global", L"全局"),WcowUtilityVmViewText(L"Scoped", L"限定作用域")}){C::ComboBoxItem item;item.Content(winrt::box_value(winrt::hstring(label)));s->Scope.Items().Append(item);}
    s->Scope.SelectedIndex(0);s->Panel.Children().Append(s->Scope);
    s->Namespace.Header(winrt::box_value(WcowUtilityVmViewText(L"Registered namespace ID (Scoped only)", L"已注册的命名空间 ID（仅限定作用域）")));s->Panel.Children().Append(s->Namespace);
    s->Memory.Header(winrt::box_value(WcowUtilityVmViewText(L"Memory (MB, even number)", L"内存（MB，偶数）")));s->Memory.Text(L"1024");s->Panel.Children().Append(s->Memory);
    s->Processors.Header(winrt::box_value(WcowUtilityVmViewText(L"Processors", L"处理器数量")));s->Processors.Text(L"2");s->Panel.Children().Append(s->Processors);
    s->Create.Content(winrt::box_value(WcowUtilityVmViewText(L"Create managed utility VM", L"创建受管实用虚拟机")));s->Panel.Children().Append(s->Create);
    s->Status.Text(WcowUtilityVmViewText(L"Refresh base layers before creating. Start the new host from the managed machine library.", L"创建前请刷新基础层。可从受管虚拟机库启动新主机。"));
    s->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);s->Panel.Children().Append(s->Status);
    C::ScrollViewer scroll;scroll.Content(s->Panel);scroll.MaxHeight(620);
    s->Dialog.Title(winrt::box_value(WcowUtilityVmViewText(L"Windows container host", L"Windows 容器主机")));s->Dialog.Content(scroll);s->Dialog.CloseButtonText(WcowUtilityVmViewText(L"Close", L"关闭"));s->Dialog.XamlRoot(anchor.XamlRoot());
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
            s->Status.Text(WcowUtilityVmViewText(L"Only ready owned layers are listed. UtilityVM boot assets are verified when the worker starts.", L"仅列出已就绪的受管层。工作进程启动时将验证 UtilityVM 启动资源。"));
        }
        s->Busy=false;s->Enable(true);
    });
    s->Create.Click([s](auto const&,auto const&)->winrt::fire_and_forget
    {
        if(s->Busy||s->Closed)co_return;winrt::hresult_error error(S_OK);nlohmann::json request,result;
        try
        {
            if(s->Layers.SelectedIndex()<0)throw winrt::hresult_invalid_argument(WcowUtilityVmViewText(L"Select an owned ready base layer.", L"请选择已就绪的受管基础层。"));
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
        else s->Status.Text(WcowUtilityVmViewText(L"Registered. Refresh the library and start the new Windows container host.", L"注册成功。请刷新虚拟机库并启动新的 Windows 容器主机。"));
    });
    s->Dialog.Closing([s](auto const&,auto const& args){if(s->Busy)args.Cancel(true);});
    co_await s->Dialog.ShowAsync();s->Closed=true;
}
}
