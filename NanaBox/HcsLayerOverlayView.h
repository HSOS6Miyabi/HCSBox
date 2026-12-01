// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsNamespaceIdentity.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <functional>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsOverlayManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !execute) co_return;
    struct State
    {
        static winrt::hstring Text(wchar_t const* en, wchar_t const* zh)
        { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? zh : en; }
        Controls::ContentDialog Dialog;
        Controls::ComboBox Actions, Leases, Disks, Filter;
        Controls::ListView Parents;
        Controls::TextBox Owner;
        Controls::TextBlock Details, Result;
        Controls::CheckBox Confirm;
        Controls::Button Refresh;
        Json Snapshot;
        std::function<Json(Json const&)> Execute;
        bool Busy = false, Closed = false, Ready = false;
        static std::string Selected(Controls::ComboBox const& box)
        {
            if (box.SelectedIndex() < 0) return {};
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(box.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        }
        std::string Action() const { return Selected(Actions); }
        Json Lease() const
        {
            auto id = Selected(Leases);
            if (Ready) for (auto const& item : Snapshot.at("Overlays").at("Leases")) if (item.at("Id") == id) return item;
            return nullptr;
        }
        void SelectOwner()
        {
            auto item = Lease();
            if (!item.is_null() && Action() != "HcsLayerAcquireOverlayLease" && !item.at("Owners").empty())
                Owner.Text(winrt::to_hstring(item.at("Owners").at(0).get<std::string>()));
        }
        void Form()
        {
            bool create = Action() == "HcsLayerCreateOverlayLease", recover = Action() == "HcsLayerRecoverOverlayLease";
            Leases.Visibility(create ? Xaml::Visibility::Collapsed : Xaml::Visibility::Visible);
            Disks.Visibility(create ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Parents.Visibility(Disks.Visibility()); Filter.Visibility(Disks.Visibility());
            Confirm.Visibility(recover ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Actions.IsEnabled(!Busy); Leases.IsEnabled(!Busy); Disks.IsEnabled(!Busy); Parents.IsEnabled(!Busy);
            Filter.IsEnabled(!Busy); Owner.IsEnabled(!Busy); Confirm.IsEnabled(!Busy); Refresh.IsEnabled(!Busy);
            auto item = Lease(); bool eligible = false;
            if (create) eligible = Disks.SelectedIndex() >= 0 && Parents.SelectedItems().Size() > 0;
            else if (!item.is_null())
            {
                eligible = recover ? (item.at("Phase") == "Pending" || item.at("Phase") == "Uncertain") : item.at("Phase") == "Ready";
                Details.Text(winrt::to_hstring(item.dump(2)));
            }
            if (create || item.is_null()) Details.Text(L"");
            Dialog.IsPrimaryButtonEnabled(!Busy && Ready && eligible && !Owner.Text().empty() &&
                (!recover || (Confirm.IsChecked() && Confirm.IsChecked().Value())));
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool read)
        {
            if (Busy || Closed) co_return;
            Busy = true; Form(); auto ui = winrt::apartment_context();
            Json response; winrt::hstring error;
            try
            {
                Json request{{"Version", 1}, {"Action", read ? "HcsLayerOverlayList" : Action()}};
                if (!read)
                {
                    request["ExpectedRevision"] = Snapshot.at("Overlays").at("Revision");
                    request["ConsumerId"] = CanonicalNativeCheckpointId(winrt::to_string(Owner.Text()));
                    if (Action() == "HcsLayerCreateOverlayLease")
                    {
                        request["DiskId"] = Selected(Disks); request["FilterType"] = Selected(Filter);
                        request["ExpectedDiskRevision"] = Snapshot.at("Disks").at("Revision");
                        request["ExpectedLayerRevision"] = Snapshot.at("Catalog").at("Revision");
                        request["Parents"] = Json::array();
                        for (auto const& choice : Parents.Items())
                        {
                            std::uint32_t index = 0;
                            if (Parents.SelectedItems().IndexOf(choice, index))
                                request["Parents"].push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(choice.as<Controls::ListViewItem>().Tag())));
                        }
                    }
                    else
                    {
                        request["Id"] = Selected(Leases);
                        if (Action() == "HcsLayerRecoverOverlayLease")
                        { request["ExpectedOperationId"] = Lease().at("OperationId"); request["Confirmed"] = true; }
                    }
                }
                Ready = false;
                co_await winrt::resume_background(); response = Execute(request);
            }
            catch (...) { error = Mile::WinRT::ToHResultError().message(); }
            co_await ui;
            if (Closed) co_return;
            if (error.empty()) try
            {
                if (!response.at("Overlays").at("Leases").is_array() || response.at("Overlays").at("Leases").size() > 4096 ||
                    !response.at("Disks").at("Layers").is_array() || !response.at("Catalog").at("Layers").is_array()) throw winrt::hresult_invalid_argument();
                Snapshot = std::move(response); Leases.Items().Clear(); Disks.Items().Clear(); Parents.Items().Clear();
                for (auto const& item : Snapshot.at("Overlays").at("Leases"))
                {
                    if (item.at("Phase") == "Released") continue;
                    Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>())));
                    choice.Content(winrt::box_value(winrt::to_hstring(item.at("Phase").get<std::string>() + " · " + item.at("Id").get<std::string>())));
                    Leases.Items().Append(choice);
                }
                for (auto const& item : Snapshot.at("Disks").at("Layers"))
                {
                    if (item.at("Phase") != "Ready" || !item.at("References").empty()) continue;
                    bool retained = false;
                    for (auto const& lease : Snapshot.at("Overlays").at("Leases"))
                        retained = retained || (lease.at("Phase") != "Released" && lease.at("DiskId") == item.at("Id"));
                    if (retained) continue;
                    Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>()))); choice.Content(choice.Tag()); Disks.Items().Append(choice);
                }
                for (auto const& item : Snapshot.at("Catalog").at("Layers"))
                {
                    if (item.at("Phase") != "Ready" || item.at("Kind") != "ReadOnly") continue;
                    Controls::ListViewItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>()))); choice.Content(choice.Tag()); Parents.Items().Append(choice);
                }
                Ready = true;
                if (Leases.Items().Size()) Leases.SelectedIndex(0);
                if (Disks.Items().Size()) Disks.SelectedIndex(0);
                SelectOwner(); Confirm.IsChecked(false);
                Result.Text(read ? L"" : Snapshot.value("Success", false) ? Text(L"Overlay lease operation completed.", L"覆盖层租约操作完成。") :
                    Text(L"Operation uncertain. Keep the disk and use explicit recovery after refreshing.", L"操作状态不确定。请保留磁盘，刷新后显式恢复。"));
            }
            catch (...) { Ready = false; error = Mile::WinRT::ToHResultError().message(); }
            if (!error.empty()) Result.Text(error);
            Busy = false; Form();
        }
    };
    auto state = std::make_shared<State>(); state->Execute = std::move(execute);
    std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot()); state->Dialog.Title(winrt::box_value(State::Text(L"Owned overlay volume leases", L"受管覆盖层卷租约")));
    state->Dialog.PrimaryButtonText(State::Text(L"Apply", L"应用")); state->Dialog.CloseButtonText(State::Text(L"Close", L"关闭"));
    state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    for (auto const& [action, label] : {std::pair{L"HcsLayerCreateOverlayLease", State::Text(L"Mount scratch disk and create overlay lease", L"挂载临时磁盘并创建覆盖层租约")},
        {L"HcsLayerAcquireOverlayLease", State::Text(L"Acquire another owner reference", L"增加所有者引用")},
        {L"HcsLayerReleaseOverlayLease", State::Text(L"Release owner; last owner detaches disk", L"释放所有者，最后一个所有者会分离磁盘")},
        {L"HcsLayerRecoverOverlayLease", State::Text(L"Recover failed overlay and detach owned disk", L"恢复失败的覆盖层并分离受管磁盘")}})
    { Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(action)); choice.Content(winrt::box_value(label)); state->Actions.Items().Append(choice); }
    state->Actions.SelectedIndex(0);
    for (auto type : {L"WCIFS", L"UnionFS"})
    { Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(winrt::hstring(type))); choice.Content(choice.Tag()); state->Filter.Items().Append(choice); }
    state->Filter.SelectedIndex(0); state->Filter.Header(winrt::box_value(State::Text(L"Overlay filesystem filter", L"覆盖层文件系统筛选器")));
    state->Leases.Header(winrt::box_value(State::Text(L"Overlay lease", L"覆盖层租约")));
    state->Disks.Header(winrt::box_value(State::Text(L"Ready scratch disk (must already be formatted)", L"就绪临时磁盘（须已格式化）")));
    state->Parents.Header(winrt::box_value(State::Text(L"Read-only antecedents in catalog order", L"只读前置层（按目录顺序）")));
    state->Parents.SelectionMode(Controls::ListViewSelectionMode::Multiple); state->Parents.MaxHeight(160);
    state->Owner.Header(winrt::box_value(State::Text(L"Consumer UUID (retain to release)", L"使用者 UUID（保留以便释放）")));
    state->Owner.Text(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId()));
    state->Confirm.Content(winrt::box_value(State::Text(L"Detach this failed overlay and its owned scratch disk", L"分离此失败的覆盖层及其受管临时磁盘")));
    state->Refresh.Content(winrt::box_value(State::Text(L"Refresh all storage catalogs", L"刷新所有存储目录")));
    Controls::StackPanel panel; panel.Spacing(12); panel.MinWidth(440); panel.MaxWidth(760);
    Controls::TextBlock note; note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(State::Text(L"This mounts only an owned formatted scratch VHDX, without a drive letter. The mount persists until its last owner releases it. Host support is unverified. Directory filter leases and container runtime storage are separate workflows.",
        L"仅挂载已格式化的受管临时 VHDX，不分配盘符。挂载会持续到最后一个所有者释放。尚未验证宿主支持。目录筛选器租约和容器运行时存储是独立流程。"));
    for (auto const& control : {note.as<Xaml::UIElement>(), state->Actions.as<Xaml::UIElement>(), state->Leases.as<Xaml::UIElement>(), state->Disks.as<Xaml::UIElement>(),
        state->Filter.as<Xaml::UIElement>(), state->Parents.as<Xaml::UIElement>(), state->Owner.as<Xaml::UIElement>(), state->Confirm.as<Xaml::UIElement>(),
        state->Refresh.as<Xaml::UIElement>(), state->Details.as<Xaml::UIElement>(), state->Result.as<Xaml::UIElement>()}) panel.Children().Append(control);
    state->Details.TextWrapping(Xaml::TextWrapping::Wrap); state->Details.IsTextSelectionEnabled(true); state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::ScrollViewer scroll; scroll.MaxHeight(680); scroll.Content(panel); state->Dialog.Content(scroll);
    state->Actions.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Confirm.IsChecked(false); s->SelectOwner(); s->Form(); } });
    state->Leases.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->SelectOwner(); s->Form(); } });
    state->Disks.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Parents.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Owner.TextChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Checked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Unchecked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Refresh.Click([weak](auto const&, auto const&) -> winrt::fire_and_forget { if (auto s = weak.lock()) co_await s->Run(true); });
    state->Dialog.PrimaryButtonClick([weak](auto const&, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget
    { args.Cancel(true); auto deferral = args.GetDeferral(); if (auto s = weak.lock()) co_await s->Run(false); deferral.Complete(); });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Closed = true; s->Dialog.Hide(); } });
    co_await state->Run(true);
    if (!state->Closed && anchor.IsLoaded()) co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
