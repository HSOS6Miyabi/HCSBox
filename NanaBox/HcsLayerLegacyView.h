// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsNamespaceIdentity.h"
#include "HcsLayerOverlayView.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <shobjidl.h>
#include <functional>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsLegacyManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, HWND ownerWindow,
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
        Controls::ComboBox Actions, Leases, Disks;
        Controls::ListView Parents;
        Controls::TextBox Owner;
        Controls::TextBlock Details, Result, Folder;
        Controls::Button Browse, Refresh;
        Controls::CheckBox Confirm;
        std::string SelectedFolder;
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
            if (Ready) for (auto const& item : Snapshot.at("Legacy").at("Leases")) if (item.at("Id") == id) return item;
            return nullptr;
        }
        void SelectOwner()
        {
            auto item = Lease();
            if (!item.is_null() && Action() != "HcsLayerAcquireLegacyLease" && !item.at("Owners").empty())
                Owner.Text(winrt::to_hstring(item.at("Owners").at(0).get<std::string>()));
        }
        void Form()
        {
            auto action = Action(); bool create = action == "HcsLayerInitializeLegacyWritable",
                recover = action == "HcsLayerRecoverLegacyLease", exportLayer = action == "HcsLayerExportLegacyWritable";
            Leases.Visibility(create ? Xaml::Visibility::Collapsed : Xaml::Visibility::Visible);
            Disks.Visibility(create ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed); Parents.Visibility(Disks.Visibility());
            Browse.Visibility(exportLayer ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed); Folder.Visibility(Browse.Visibility());
            Confirm.Visibility(create || recover ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Confirm.Content(winrt::box_value(create ? Text(L"Initialize legacy filesystem and registry data on this owned scratch disk", L"在此受管临时磁盘上初始化旧式文件系统和注册表数据") :
                Text(L"Recover this failed legacy session by detaching its owned disk; retain all data", L"分离受管磁盘以恢复此失败的旧式会话，并保留全部数据")));
            Actions.IsEnabled(!Busy); Leases.IsEnabled(!Busy); Disks.IsEnabled(!Busy); Parents.IsEnabled(!Busy);
            Owner.IsEnabled(!Busy); Browse.IsEnabled(!Busy); Refresh.IsEnabled(!Busy); Confirm.IsEnabled(!Busy);
            auto item = Lease(); bool eligible = false;
            if (create) eligible = Disks.SelectedIndex() >= 0 && Parents.SelectedItems().Size() > 0;
            else if (!item.is_null())
            {
                eligible = recover ? (item.at("Phase") == "Pending" || item.at("Phase") == "Uncertain") : item.at("Phase") == "Ready";
                if (exportLayer && item.at("Owners").size() != 1) eligible = false;
                Details.Text(winrt::to_hstring(item.dump(2)));
            }
            if (create || item.is_null()) Details.Text(L"");
            Dialog.IsPrimaryButtonEnabled(!Busy && Ready && eligible && !Owner.Text().empty() &&
                (!exportLayer || !SelectedFolder.empty()) && (!(create || recover) || (Confirm.IsChecked() && Confirm.IsChecked().Value())));
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool read)
        {
            if (Busy || Closed) co_return;
            Busy = true; Form(); auto ui = winrt::apartment_context(); Json response; winrt::hstring error;
            try
            {
                Json request{{"Version", 1}, {"Action", read ? "HcsLayerLegacyLeaseList" : Action()}};
                if (!read)
                {
                    request["ExpectedRevision"] = Snapshot.at("Legacy").at("Revision");
                    request["ConsumerId"] = CanonicalNativeCheckpointId(winrt::to_string(Owner.Text()));
                    if (Action() == "HcsLayerInitializeLegacyWritable")
                    {
                        request["DiskId"] = Selected(Disks); request["ExpectedDiskRevision"] = Snapshot.at("Disks").at("Revision");
                        request["ExpectedLayerRevision"] = Snapshot.at("Catalog").at("Revision"); request["Confirmed"] = true; request["Parents"] = Json::array();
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
                        if (Action() == "HcsLayerRecoverLegacyLease") { request["ExpectedOperationId"] = Lease().at("OperationId"); request["Confirmed"] = true; }
                        if (Action() == "HcsLayerExportLegacyWritable") request["Folder"] = SelectedFolder;
                    }
                }
                Ready = false; co_await winrt::resume_background(); response = Execute(request);
            }
            catch (...) { error = Mile::WinRT::ToHResultError().message(); }
            co_await ui; if (Closed) co_return;
            if (error.empty()) try
            {
                if (!response.at("Legacy").at("Leases").is_array() || response.at("Legacy").at("Leases").size() > 4096 ||
                    !response.at("Disks").at("Layers").is_array() || !response.at("Catalog").at("Layers").is_array()) throw winrt::hresult_invalid_argument();
                Snapshot = std::move(response); Leases.Items().Clear(); Disks.Items().Clear(); Parents.Items().Clear();
                for (auto const& item : Snapshot.at("Legacy").at("Leases"))
                {
                    if (item.at("Phase") == "Released") continue;
                    Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>())));
                    choice.Content(winrt::box_value(winrt::to_hstring(item.at("Phase").get<std::string>() + " · " + item.at("Id").get<std::string>()))); Leases.Items().Append(choice);
                }
                for (auto const& item : Snapshot.at("Disks").at("Layers"))
                {
                    if (item.at("Phase") != "Ready" || !item.at("References").empty()) continue;
                    bool retained = false;
                    for (auto key : {"Legacy", "Overlays"}) for (auto const& lease : Snapshot.at(key).at("Leases"))
                        retained = retained || (lease.at("Phase") != "Released" && lease.at("DiskId") == item.at("Id"));
                    if (retained) continue;
                    Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>()))); choice.Content(choice.Tag()); Disks.Items().Append(choice);
                }
                for (auto const& item : Snapshot.at("Catalog").at("Layers"))
                {
                    if (item.at("Phase") != "Ready" || item.at("Kind") != "ReadOnly") continue;
                    Controls::ListViewItem choice; choice.Tag(winrt::box_value(winrt::to_hstring(item.at("Id").get<std::string>()))); choice.Content(choice.Tag()); Parents.Items().Append(choice);
                }
                Ready = true; if (Leases.Items().Size()) Leases.SelectedIndex(0); if (Disks.Items().Size()) Disks.SelectedIndex(0);
                SelectOwner(); Confirm.IsChecked(false);
                Result.Text(read ? L"" : Snapshot.value("Success", false) ? Text(L"Legacy writable operation completed.", L"旧式可写层操作完成。") :
                    Text(L"Operation uncertain. Retain the disk, hives and export files; refresh before explicit recovery.", L"操作状态不确定。请保留磁盘、注册表配置单元和导出文件，刷新后再显式恢复。"));
            }
            catch (...) { Ready = false; error = Mile::WinRT::ToHResultError().message(); }
            if (!error.empty()) Result.Text(error); Busy = false; Form();
        }
    };
    auto state = std::make_shared<State>(); state->Execute = std::move(execute); std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot()); state->Dialog.Title(winrt::box_value(State::Text(L"Legacy writable mount leases", L"旧式可写层挂载租约")));
    state->Dialog.PrimaryButtonText(State::Text(L"Apply", L"应用")); state->Dialog.CloseButtonText(State::Text(L"Close", L"关闭")); state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    for (auto const& [action, label] : {std::pair{L"HcsLayerInitializeLegacyWritable", State::Text(L"Mount and initialize legacy writable layer", L"挂载并初始化旧式可写层")},
        {L"HcsLayerAcquireLegacyLease", State::Text(L"Acquire another owner reference", L"增加所有者引用")},
        {L"HcsLayerExportLegacyWritable", State::Text(L"Export selected legacy writable layer", L"导出所选旧式可写层")},
        {L"HcsLayerReleaseLegacyLease", State::Text(L"Release owner; last owner detaches disk", L"释放所有者，最后一个所有者会分离磁盘")},
        {L"HcsLayerRecoverLegacyLease", State::Text(L"Recover failed session by detaching disk", L"分离磁盘以恢复失败的会话")}})
    { Controls::ComboBoxItem choice; choice.Tag(winrt::box_value(action)); choice.Content(winrt::box_value(label)); state->Actions.Items().Append(choice); }
    state->Actions.SelectedIndex(0); state->Leases.Header(winrt::box_value(State::Text(L"Legacy writable session", L"旧式可写层会话")));
    state->Disks.Header(winrt::box_value(State::Text(L"Ready scratch disk (must already be formatted)", L"就绪临时磁盘（须已格式化）")));
    state->Parents.Header(winrt::box_value(State::Text(L"Read-only antecedents in catalog order", L"只读前置层（按目录顺序）")));
    state->Parents.SelectionMode(Controls::ListViewSelectionMode::Multiple); state->Parents.MaxHeight(160);
    state->Owner.Header(winrt::box_value(State::Text(L"Consumer UUID (retain to export or release)", L"使用者 UUID（保留以便导出或释放）")));
    state->Owner.Text(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId()));
    state->Browse.Content(winrt::box_value(State::Text(L"Choose empty protected export folder…", L"选择空的受保护导出文件夹…")));
    state->Refresh.Content(winrt::box_value(State::Text(L"Refresh storage catalogs", L"刷新存储目录")));
    Controls::StackPanel panel; panel.Spacing(12); panel.MinWidth(440); panel.MaxWidth(760);
    Controls::TextBlock note; note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(State::Text(L"Legacy writable layers keep registry hives in a separate owned directory. This workflow mounts an owned formatted scratch VHDX without a drive letter, initializes or exports the legacy format, and detaches on final release. Data and journals remain. Host integration is unverified.",
        L"旧式可写层在独立受管目录中保存注册表配置单元。此流程无盘符挂载已格式化的受管临时 VHDX，初始化或导出旧式格式，并在最后一个所有者释放时分离磁盘。数据和日志均会保留。尚未验证宿主集成。"));
    for (auto const& control : {note.as<Xaml::UIElement>(), state->Actions.as<Xaml::UIElement>(), state->Leases.as<Xaml::UIElement>(), state->Disks.as<Xaml::UIElement>(),
        state->Parents.as<Xaml::UIElement>(), state->Owner.as<Xaml::UIElement>(), state->Browse.as<Xaml::UIElement>(), state->Folder.as<Xaml::UIElement>(),
        state->Confirm.as<Xaml::UIElement>(), state->Refresh.as<Xaml::UIElement>(), state->Details.as<Xaml::UIElement>(), state->Result.as<Xaml::UIElement>()}) panel.Children().Append(control);
    state->Details.TextWrapping(Xaml::TextWrapping::Wrap); state->Details.IsTextSelectionEnabled(true); state->Result.TextWrapping(Xaml::TextWrapping::Wrap); state->Folder.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::ScrollViewer scroll; scroll.MaxHeight(680); scroll.Content(panel); state->Dialog.Content(scroll);
    state->Actions.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Confirm.IsChecked(false); s->SelectOwner(); s->Form(); } });
    state->Leases.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->SelectOwner(); s->Form(); } });
    state->Disks.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Parents.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Owner.TextChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Checked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Unchecked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Refresh.Click([weak](auto const&, auto const&) -> winrt::fire_and_forget { if (auto s = weak.lock()) co_await s->Run(true); });
    state->Browse.Click([weak, ownerWindow](auto const&, auto const&)
    {
        if (auto s = weak.lock()) try
        {
            winrt::com_ptr<IFileOpenDialog> picker; winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(picker.put())));
            DWORD options = 0; winrt::check_hresult(picker->GetOptions(&options)); winrt::check_hresult(picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR));
            auto result = picker->Show(ownerWindow); if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return; winrt::check_hresult(result);
            winrt::com_ptr<IShellItem> item; winrt::check_hresult(picker->GetResult(item.put())); PWSTR path = nullptr; winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
            struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{path}; s->SelectedFolder = winrt::to_string(path); s->Folder.Text(path); s->Form();
        }
        catch (...) { s->Result.Text(Mile::WinRT::ToHResultError().message()); }
    });
    state->Dialog.PrimaryButtonClick([weak](auto const&, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget
    { args.Cancel(true); auto deferral = args.GetDeferral(); if (auto s = weak.lock()) co_await s->Run(false); deferral.Complete(); });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Closed = true; s->Dialog.Hide(); } });
    co_await state->Run(true); if (!state->Closed && anchor.IsLoaded()) co_await state->Dialog.ShowAsync(); state->Closed = true;
}

// A dialog closes before opening its successor, keeping one ContentDialog per
// XamlRoot while exposing legacy and overlay as distinct product workflows.
inline winrt::Windows::Foundation::IAsyncAction ShowHcsVolumeLeaseManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, HWND owner,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace Controls = winrt::Windows::UI::Xaml::Controls;
    if (!anchor || !anchor.IsLoaded() || !execute) co_return;
    auto text = [](wchar_t const* en, wchar_t const* zh) -> winrt::hstring
    { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? zh : en; };
    Controls::ContentDialog dialog; dialog.XamlRoot(anchor.XamlRoot()); dialog.Title(winrt::box_value(text(L"Owned storage volume workflows", L"受管存储卷工作流")));
    dialog.PrimaryButtonText(text(L"Legacy writable mounts", L"旧式可写层挂载")); dialog.SecondaryButtonText(text(L"Overlay volume leases", L"覆盖层卷租约")); dialog.CloseButtonText(text(L"Close", L"关闭"));
    dialog.DefaultButton(Controls::ContentDialogButton::Close);
    Controls::TextBlock note; note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap); note.MaxWidth(580);
    note.Text(text(L"Legacy writable mounts initialize and export a writable filesystem with a separate registry hive folder. Overlay leases attach a selected filesystem filter to an owned scratch volume.",
        L"旧式可写层挂载用于初始化和导出可写文件系统，并使用独立注册表配置单元目录。覆盖层租约则将所选文件系统筛选器附加到受管临时卷。")); dialog.Content(note);
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [dialog](auto const&, auto const&) { dialog.Hide(); });
    auto result = co_await dialog.ShowAsync(); if (!anchor.IsLoaded()) co_return;
    if (result == Controls::ContentDialogResult::Primary) co_await ShowHcsLegacyManager(anchor, owner, execute);
    else if (result == Controls::ContentDialogResult::Secondary) co_await ShowHcsOverlayManager(anchor, execute);
}
} // namespace NanaBox
