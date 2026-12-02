// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <functional>
#include <memory>
#include <Windows.h>
#include <stdexcept>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcnNamespaceContainerManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;using Json=nlohmann::json;
    if(!anchor||!anchor.IsLoaded()||!execute)co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;C::ComboBox Namespaces,Containers,Actions;
        C::CheckBox Confirm;C::Button Apply;C::TextBlock Status;
        Json Inventory;bool Busy=false,Closed=false,Ready=false;
        std::function<Json(Json const&)> Execute;
        static winrt::hstring Text(wchar_t const* en,wchar_t const* zh)
        {return PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE?zh:en;}
        void Enable(bool enabled)
        {Namespaces.IsEnabled(enabled);Containers.IsEnabled(enabled);Actions.IsEnabled(enabled);Confirm.IsEnabled(enabled);Apply.IsEnabled(enabled);}
        void Clear()
        {Ready=false;Inventory=nullptr;Namespaces.Items().Clear();Containers.Items().Clear();Confirm.IsChecked(false);}
        void Render(Json value)
        {
            Clear();Inventory=std::move(value);
            for(auto const& row:Inventory.at("Namespaces"))
            {C::ComboBoxItem item;auto properties=row.at("Properties");item.Content(winrt::box_value(winrt::to_hstring(properties.value("Name",std::string("Host namespace"))+" | "+row.at("Id").get<std::string>())));Namespaces.Items().Append(item);}
            for(auto const& row:Inventory.at("Containers"))
            {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(row.at("Selection").at("Id").get<std::string>()+" | "+row.at("Phase").get<std::string>()+" | "+(row.value("MappingAvailable",false)?"mapping verified":"mapping unavailable"))));Containers.Items().Append(item);}
            if(Namespaces.Items().Size())Namespaces.SelectedIndex(0);if(Containers.Items().Size())Containers.SelectedIndex(0);Ready=true;
        }
    };
    auto state=std::make_shared<State>();state->Execute=std::move(execute);state->Panel.Spacing(10);state->Panel.MaxWidth(680);
    C::TextBlock note;note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
    note.Text(State::Text(L"Choose an owned container and managed host network namespace. Configure networking in Container options before creation. HCS establishes the initial association; only exact native readback enables Add/Remove for that runtime. Legacy, guest/default and uncertain mappings are read-only. Existing endpoint membership uses its separate controls.",
        L"选择受管容器及宿主网络命名空间。请先在容器选项中配置网络；HCS 建立首次关联后，只有精确原生读回才能启用该运行代次的添加或移除。旧版、来宾/默认及不确定映射保持只读；端点成员仍使用原有控件。"));state->Panel.Children().Append(note);
    for(auto label:{State::Text(L"Refresh inventory",L"刷新清单"),State::Text(L"Create prepared container (no credential)",L"创建已准备容器（无凭据）"),State::Text(L"Add verified container membership",L"添加已验证的容器成员"),State::Text(L"Remove verified container membership",L"移除已验证的容器成员"),State::Text(L"Reconcile observed membership",L"协调已观测的成员状态")})
    {C::ComboBoxItem item;item.Content(winrt::box_value(label));state->Actions.Items().Append(item);}state->Actions.SelectedIndex(0);
    state->Namespaces.Header(winrt::box_value(State::Text(L"Managed HCN host namespace",L"受管 HCN 宿主命名空间")));
    state->Containers.Header(winrt::box_value(State::Text(L"Owned container incarnation",L"受管容器运行代次")));
    state->Confirm.Content(winrt::box_value(State::Text(L"Confirm the selected container and namespace operation",L"确认所选容器及命名空间操作")));
    state->Apply.Content(winrt::box_value(State::Text(L"Apply selected action",L"执行所选操作")));
    for(auto control:{state->Actions.as<winrt::Windows::UI::Xaml::UIElement>(),state->Namespaces.as<winrt::Windows::UI::Xaml::UIElement>(),state->Containers.as<winrt::Windows::UI::Xaml::UIElement>(),state->Confirm.as<winrt::Windows::UI::Xaml::UIElement>(),state->Apply.as<winrt::Windows::UI::Xaml::UIElement>()})state->Panel.Children().Append(control);
    state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    state->Dialog.Title(winrt::box_value(State::Text(L"Container network namespace membership",L"容器网络命名空间成员")));state->Dialog.Content(state->Panel);
    state->Dialog.CloseButtonText(State::Text(L"Close",L"关闭"));state->Dialog.DefaultButton(C::ContentDialogButton::Close);state->Dialog.XamlRoot(anchor.XamlRoot());
    std::weak_ptr<State> weak=state;
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto state=weak.lock();if(!state||state->Busy||state->Closed)co_return;
        auto action=state->Actions.SelectedIndex();Json request={{"Action","HcnNamespaceContainerInventory"}};
        try
        {
            if(action!=0)
            {
                if(!state->Ready||!state->Confirm.IsChecked().Value())throw std::runtime_error("Refresh inventory and explicitly confirm the selected action.");
                auto ns=state->Namespaces.SelectedIndex(),container=state->Containers.SelectedIndex();
                if(ns<0||container<0)throw std::runtime_error("Select a managed namespace and owned container.");
                auto namespaceRow=state->Inventory.at("Namespaces").at(ns),containerRow=state->Inventory.at("Containers").at(container);
                if(action==1)
                {
                    if(containerRow.at("ConfiguredNamespaceId")!=namespaceRow.at("Id"))throw std::runtime_error("Select this namespace and its owned endpoints in Container options before creation.");
                    request={{"Version",1},{"Action","HcsContainerCreate"},{"Id",containerRow.at("Selection").at("Id")},
                        {"ExpectedEpoch",containerRow.at("Selection").at("Epoch")},{"ExpectedRevision",state->Inventory.at("CatalogRevision")},{"Confirmed",true}};
                }
                else
                {
                    if((action==2||action==3)&&!containerRow.value("MappingAvailable",false))throw std::runtime_error("This runtime has no verified provider-observed mapping. Create with a prepared namespace or reconcile retained ownership.");
                    request={{"Action",action==2?"HcnNamespaceContainerAdd":action==3?"HcnNamespaceContainerRemove":"HcnNamespaceContainerReconcile"},
                        {"NamespaceId",namespaceRow.at("Id")},{"ExpectedNamespaceProperties",namespaceRow.at("Properties")},
                        {"ExpectedCatalogRevision",state->Inventory.at("CatalogRevision")},{"ExpectedMembershipRevision",state->Inventory.at("MembershipRevision")},{"Selection",containerRow.at("Selection")}};
                }
            }
        }
        catch(std::exception const& error){state->Status.Text(winrt::to_hstring(error.what()));co_return;}
        state->Busy=true;state->Enable(false);state->Ready=false;state->Confirm.IsChecked(false);winrt::apartment_context ui;
        Json result,inventory;std::string error;
        co_await winrt::resume_background();
        try
        {
            result=state->Execute(request);
            if(action!=0)inventory=state->Execute({{"Action","HcnNamespaceContainerInventory"}});else inventory=result;
        }
        catch(...){error="The operation or inventory could not be verified. Retained intents and runtime ownership are preserved. Inspect before retrying.";}
        co_await ui;
        if(!state->Closed)
        {
            if(error.empty()){state->Render(std::move(inventory));state->Status.Text(winrt::to_hstring(result.dump(2)));}
            else{state->Clear();state->Status.Text(winrt::to_hstring(error));}
            state->Enable(true);
        }
        state->Busy=false;
    };
    for(auto box:{state->Namespaces,state->Containers,state->Actions})
        box.SelectionChanged([weak](auto&&,auto&&){if(auto value=weak.lock())value->Confirm.IsChecked(false);});
    state->Apply.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& args){if(auto state=weak.lock())if(state->Busy)args.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto state=weak.lock())state->Closed=true;});apply();co_await state->Dialog.ShowAsync();
}
}
