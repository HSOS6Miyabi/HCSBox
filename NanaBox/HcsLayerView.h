// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include "HcsNamespaceIdentity.h"
#include "HcsLayerOverlayView.h"
#include "HcsLayerLegacyView.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <shobjidl.h>
#include <functional>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsLayerManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, HWND owner,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !execute) co_return;
    struct State
    {
        static std::string DisplayLabel(std::string const& value)
        {
            if(value == "Registered") return winrt::to_string(Text(L"Registered", L"已注册"));
            if(value == "Creating") return winrt::to_string(Text(L"Creating", L"正在创建"));
            if(value == "Created") return winrt::to_string(Text(L"Created", L"已创建"));
            if(value == "Starting") return winrt::to_string(Text(L"Starting", L"正在启动"));
            if(value == "Running") return winrt::to_string(Text(L"Running", L"正在运行"));
            if(value == "Stopping") return winrt::to_string(Text(L"Stopping", L"正在停止"));
            if(value == "Stopped") return winrt::to_string(Text(L"Stopped", L"已停止"));
            if(value == "Terminated") return winrt::to_string(Text(L"Terminated", L"已终止"));
            if(value == "Failed") return winrt::to_string(Text(L"Failed", L"失败"));
            if(value == "Unknown") return winrt::to_string(Text(L"Unknown", L"未知"));
            if(value == "Ready") return winrt::to_string(Text(L"Ready", L"就绪"));
            if(value == "Deleted") return winrt::to_string(Text(L"Deleted", L"已删除"));
            if(value == "ReadOnly") return winrt::to_string(Text(L"ReadOnly", L"只读"));
            if(value == "Writable") return winrt::to_string(Text(L"Writable", L"可写"));
            if(value == "Scratch") return winrt::to_string(Text(L"Scratch", L"临时磁盘"));
            if(value == "Active") return winrt::to_string(Text(L"Active", L"活动"));
            if(value == "Exited") return winrt::to_string(Text(L"Exited", L"已退出"));
            if(value == "Pending") return winrt::to_string(Text(L"Pending", L"等待中"));
            if(value == "Retained") return winrt::to_string(Text(L"Retained", L"已保留"));
            return value;
        }
        static winrt::hstring Text(wchar_t const* english, wchar_t const* chinese)
        { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english; }
        Controls::ContentDialog Dialog;
        Controls::ComboBox Actions, Layers;
        Controls::ListView Parents;
        Controls::TextBlock Result, Folder;
        Controls::Button Browse, Refresh;
        Controls::CheckBox Confirm;
        Controls::TextBox Capacity, Consumer;
        Json Catalog = {{"Revision", 0}, {"Layers", Json::array()}};
        std::function<Json(Json const&)> Execute;
        bool Busy = false, Closed = false, CatalogReady = false;
        std::string SelectedFolder;
        std::string Action() const
        {
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(Actions.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        }
        bool DiskAction() const
        {auto action=Action();return action=="HcsLayerCreateVirtualDisk"||action=="HcsLayerFormatVirtualDisk"||action=="HcsLayerDeleteVirtualDisk"||action=="HcsLayerDiscardVirtualDisk";}
        bool FilterAction() const
        {auto action=Action();return action=="HcsLayerAttachStorageFilter"||action=="HcsLayerDetachStorageFilter"||action=="HcsLayerRecoverStorageFilter";}
        bool SelectedReady() const
        {
            if(Layers.SelectedIndex()<0)return false;
            auto id=winrt::to_string(winrt::unbox_value<winrt::hstring>(Layers.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
            for(auto const& entry:Catalog.at("Layers"))if(entry.at("Id")==id)
            {
                if(FilterAction())
                {
                    if(entry.at("Kind")!="Writable")return false;
                    if(Action()=="HcsLayerRecoverStorageFilter")return
                        (entry.at("Phase")=="Pending"||entry.at("Phase")=="Uncertain")&&entry.at("References").size()==1&&
                        (entry.at("Operation")=="AttachStorageFilter"||entry.at("Operation")=="DetachStorageFilter");
                    bool const activeFilter=entry.at("Operation")=="AttachStorageFilter";
                    bool const referenced=!entry.at("References").empty();
                    return entry.at("Phase")=="Ready"&&(Action()=="HcsLayerDetachStorageFilter"?
                        activeFilter&&referenced:activeFilter||!referenced);
                }
                return Action()=="HcsLayerDiscardVirtualDisk"?
                    (entry.at("Phase")=="Pending"||entry.at("Phase")=="Uncertain"):entry.at("Phase")=="Ready";
            }
            return false;
        }
        std::uint64_t CapacityBytes() const
        {
            auto text=winrt::to_string(Capacity.Text());std::uint64_t mib=0;
            if(text.empty()||text.size()>8)throw winrt::hresult_invalid_argument(L"Enter a scratch disk size from 64 to 16777216 MiB.");
            for(char digit:text)
            {if(digit<'0'||digit>'9')throw winrt::hresult_invalid_argument(L"Enter a whole number of MiB.");mib=mib*10+static_cast<unsigned>(digit-'0');}
            if(mib<64||mib>16777216)throw winrt::hresult_invalid_argument(L"Enter a scratch disk size from 64 to 16777216 MiB.");
            return mib*1024*1024;
        }
        void Form()
        {
            auto action = Action();
            bool createLayer = action == "HcsLayerImport" || action == "HcsLayerInitializeWritable";
            bool createDisk=action=="HcsLayerCreateVirtualDisk",formatDisk=action=="HcsLayerFormatVirtualDisk";
            bool destroy=action=="HcsLayerDestroy"||action=="HcsLayerDeleteVirtualDisk"||action=="HcsLayerDiscardVirtualDisk";
            bool recoverFilter=action=="HcsLayerRecoverStorageFilter";
            bool create=createLayer||createDisk;
            bool folder = action == "HcsLayerImport" || action == "HcsLayerExport";
            Parents.Visibility(createLayer ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Capacity.Visibility(createDisk?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);Capacity.IsEnabled(!Busy);
            Consumer.Visibility(FilterAction()?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);Consumer.IsEnabled(!Busy);
            Layers.Header(winrt::box_value(DiskAction()?Text(L"Managed scratch disk",L"管理的临时磁盘"):Text(L"Managed layer",L"管理的存储层")));
            Layers.Visibility(create ? Xaml::Visibility::Collapsed : Xaml::Visibility::Visible);
            Browse.Visibility(folder ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Folder.Visibility(Browse.Visibility());
            Confirm.Visibility(destroy||formatDisk||recoverFilter ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Confirm.Content(winrt::box_value(recoverFilter?Text(L"Detach this failed filter lease using its recorded owner and operation",L"按已记录的所有者和操作分离失败的筛选器租约"):action=="HcsLayerDiscardVirtualDisk"?Text(L"Permanently discard this failed scratch disk; its contents will be lost",L"永久丢弃此失败临时磁盘，内容将丢失"):formatDisk?Text(L"Erase and format this managed scratch disk",L"清除并格式化此受管临时磁盘"):DiskAction()?Text(L"Permanently delete this managed scratch disk",L"永久删除此受管临时磁盘"):Text(L"Permanently delete this owned layer",L"永久删除此管理层")));
            Actions.IsEnabled(!Busy); Layers.IsEnabled(!Busy); Parents.IsEnabled(!Busy);
            Dialog.IsSecondaryButtonEnabled(!Busy);
            Browse.IsEnabled(!Busy); Refresh.IsEnabled(!Busy); Confirm.IsEnabled(!Busy);
            Dialog.IsPrimaryButtonEnabled(!Busy && CatalogReady && (create || SelectedReady()) &&
                (!folder || !SelectedFolder.empty()) &&
                (!FilterAction() || !Consumer.Text().empty()) &&
                ((!destroy&&!formatDisk&&!recoverFilter) || (Confirm.IsChecked() && Confirm.IsChecked().Value())));
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool read)
        {
            if (Busy || Closed) co_return;
            Busy = true; Form();
            auto ui = winrt::apartment_context();
            Json response; winrt::hstring error;
            try
            {
                Json request{{"Version", 1}, {"Action", read ? (DiskAction()?"HcsLayerVirtualDiskList":"HcsLayerList") : Action()}};
                if (!read)
                {
                    auto action = Action(); request["ExpectedRevision"] = Catalog.at("Revision");
                    if (action == "HcsLayerImport" || action == "HcsLayerInitializeWritable")
                    {
                        request["Parents"] = Json::array();
                        // Catalog order is the persisted antecedent order.
                        for (auto const& item : Parents.Items())
                            if (Parents.SelectedItems().IndexOf(item, Index))
                                request["Parents"].push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(item.as<Controls::ListViewItem>().Tag())));
                    }
                    else if(action=="HcsLayerCreateVirtualDisk")request["CapacityBytes"]=CapacityBytes();
                    else request["Id"] = winrt::to_string(winrt::unbox_value<winrt::hstring>(Layers.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
                    if(FilterAction())request["ConsumerId"]=CanonicalNativeCheckpointId(winrt::to_string(Consumer.Text()));
                    if(action=="HcsLayerDiscardVirtualDisk"||action=="HcsLayerRecoverStorageFilter")
                        for(auto const& disk:Catalog.at("Layers"))if(disk.at("Id")==request.at("Id"))request["ExpectedOperationId"]=disk.at("OperationId");
                    if (action == "HcsLayerImport" || action == "HcsLayerExport") request["Folder"] = SelectedFolder;
                    if (action == "HcsLayerDestroy"||action=="HcsLayerFormatVirtualDisk"||action=="HcsLayerDeleteVirtualDisk"||action=="HcsLayerDiscardVirtualDisk"||action=="HcsLayerRecoverStorageFilter") request["Confirmed"] = true;
                }
                CatalogReady=false;
                co_await winrt::resume_background();
                response = Execute(request);
            }
            catch (...) { error = Mile::WinRT::ToHResultError().message(); }
            co_await ui;
            if (Closed) co_return;
            if (error.empty()) try
            {
                auto next=response.at(DiskAction()?"Disks":"Catalog");
                if(!next.is_object()||!next.at("Layers").is_array()||next.at("Layers").size()>4096)
                    throw winrt::hresult_invalid_argument(Text(L"The storage catalog response is invalid.", L"存储目录响应无效。"));
                (void)HcsLayers::Unsigned(next.at("Revision"));
                Catalog=std::move(next);Layers.Items().Clear(); Parents.Items().Clear();
                for (auto const& layer : Catalog.at("Layers"))
                {
                    if (layer.at("Phase") == "Deleted") continue;
                    auto id = layer.at("Id").get<std::string>();
                    auto label = winrt::to_hstring(DisplayLabel(layer.at("Kind").get<std::string>()) + " · " +
                        DisplayLabel(layer.at("Phase").get<std::string>()) + " · " + id);
                    Controls::ComboBoxItem choice; choice.Content(winrt::box_value(label)); choice.Tag(winrt::box_value(winrt::to_hstring(id)));
                    Layers.Items().Append(choice);
                    if (layer.at("Phase") == "Ready" && layer.at("Kind") == "ReadOnly")
                    {
                        Controls::ListViewItem parent; parent.Content(winrt::box_value(label)); parent.Tag(choice.Tag()); Parents.Items().Append(parent);
                    }
                }
                if (Layers.Items().Size()) Layers.SelectedIndex(0);
                Result.Text(read ? L"" : response.value("Success", false) ? State::Text(L"Operation completed.", L"操作完成。") :
                    State::Text(L"Operation is unconfirmed; retain its files and refresh the catalog.", L"操作未确认，请保留文件并刷新目录。"));
                Confirm.IsChecked(false);
                CatalogReady=true;
            }
            catch(...){CatalogReady=false;error=Mile::WinRT::ToHResultError().message();}
            if(!error.empty())Result.Text(error);
            Busy = false; Form();
        }
        std::uint32_t Index = 0;
    };
    auto state = std::make_shared<State>(); state->Execute = std::move(execute);
    std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot()); state->Dialog.Title(winrt::box_value(State::Text(L"Container storage layers", L"容器存储层")));
    state->Dialog.PrimaryButtonText(State::Text(L"Apply", L"应用")); state->Dialog.CloseButtonText(State::Text(L"Close", L"关闭"));
    state->Dialog.SecondaryButtonText(State::Text(L"Owned volume workflows…", L"受管卷工作流…"));
    state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    for (auto const& [action, text] : {std::pair{L"HcsLayerImport", State::Text(L"Import read-only layer", L"导入只读层")},
        {L"HcsLayerInitializeWritable", State::Text(L"Create writable layer", L"创建可写层")},
        {L"HcsLayerAttachStorageFilter", State::Text(L"Acquire writable filter lease", L"获取可写层筛选器租约")},
        {L"HcsLayerDetachStorageFilter", State::Text(L"Release writable filter lease", L"释放可写层筛选器租约")},
        {L"HcsLayerRecoverStorageFilter", State::Text(L"Recover failed filter by detaching", L"分离并恢复失败的筛选器")},
        {L"HcsLayerExport", State::Text(L"Export selected layer", L"导出所选层")}, {L"HcsLayerDestroy", State::Text(L"Delete selected layer", L"删除所选层")},
        {L"HcsLayerCreateVirtualDisk",State::Text(L"Create managed scratch disk",L"创建受管临时磁盘")},
        {L"HcsLayerFormatVirtualDisk",State::Text(L"Format managed scratch disk",L"格式化受管临时磁盘")},
        {L"HcsLayerDeleteVirtualDisk",State::Text(L"Delete managed scratch disk",L"删除受管临时磁盘")},
        {L"HcsLayerDiscardVirtualDisk",State::Text(L"Discard failed scratch disk",L"丢弃失败的临时磁盘")}})
    {
        Controls::ComboBoxItem item; item.Tag(winrt::box_value(action)); item.Content(winrt::box_value(text)); state->Actions.Items().Append(item);
    }
    state->Actions.SelectedIndex(0);
    state->Layers.Header(winrt::box_value(State::Text(L"Managed layer", L"管理的存储层")));
    state->Parents.Header(winrt::box_value(State::Text(L"Read-only antecedents (catalog order)", L"前置只读层（按目录顺序）")));
    state->Parents.SelectionMode(Controls::ListViewSelectionMode::Multiple); state->Parents.MaxHeight(200);
    state->Browse.Content(winrt::box_value(State::Text(L"Choose protected folder…", L"选择受保护文件夹…")));
    state->Refresh.Content(winrt::box_value(State::Text(L"Refresh catalog", L"刷新目录")));
    state->Confirm.Content(winrt::box_value(State::Text(L"Permanently delete this owned layer", L"永久删除此管理层")));
    state->Capacity.Header(winrt::box_value(State::Text(L"Dynamic scratch disk capacity (MiB)",L"动态临时磁盘容量（MiB）")));state->Capacity.Text(L"1024");
    state->Consumer.Header(winrt::box_value(State::Text(L"Consumer UUID (retain this ID to release the lease)",L"使用者 UUID（保留此标识以释放租约）")));
    state->Consumer.Text(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId()));
    Controls::StackPanel panel; panel.Spacing(12); panel.MinWidth(400); panel.MaxWidth(680);
    Controls::TextBlock note; note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(State::Text(L"Container layers are separate from VM disks and checkpoints. Import/export requires an Administrators/SYSTEM protected local folder. Busy, dependent or uncertain layers cannot be deleted.", L"容器层独立于虚拟机磁盘和检查点。导入导出需选择仅管理员和 SYSTEM 可访问的本地文件夹；占用、有依赖或状态不确定的层禁止删除。"));
    panel.Children().Append(note); panel.Children().Append(state->Actions); panel.Children().Append(state->Layers);
    panel.Children().Append(state->Capacity);
    panel.Children().Append(state->Consumer);
    panel.Children().Append(state->Parents); panel.Children().Append(state->Browse); panel.Children().Append(state->Folder);
    panel.Children().Append(state->Confirm); panel.Children().Append(state->Refresh); panel.Children().Append(state->Result);
    state->Folder.TextWrapping(Xaml::TextWrapping::Wrap); state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::ScrollViewer scroll; scroll.MaxHeight(640); scroll.Content(panel); state->Dialog.Content(scroll);
    state->Actions.SelectionChanged([weak](auto const&, auto const&) -> winrt::fire_and_forget
    {if(auto s=weak.lock()){s->CatalogReady=false;s->Confirm.IsChecked(false);s->Layers.Items().Clear();s->Parents.Items().Clear();s->Catalog={{"Revision",0},{"Layers",Json::array()}};s->Form();co_await s->Run(true);}});
    state->Layers.SelectionChanged([weak](auto const&, auto const&)
    {
        if (auto s = weak.lock())
        {
            if(s->FilterAction()&&s->Action()!="HcsLayerAttachStorageFilter")
            {
                s->Consumer.Text(L"");
                if(s->SelectedReady())
                {
                    auto id=winrt::to_string(winrt::unbox_value<winrt::hstring>(s->Layers.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
                    for(auto const& layer:s->Catalog.at("Layers"))if(layer.at("Id")==id&&!layer.at("References").empty())
                        s->Consumer.Text(winrt::to_hstring(layer.at("References").at(0).get<std::string>()));
                }
            }
            s->Form();
        }
    });
    state->Consumer.TextChanged([weak](auto const&, auto const&) {if(auto s=weak.lock())s->Form();});
    state->Confirm.Checked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Unchecked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Browse.Click([weak, owner](auto const&, auto const&)
    {
        if (auto s = weak.lock()) try
        {
            winrt::com_ptr<IFileOpenDialog> picker;
            winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(picker.put())));
            DWORD options = 0; winrt::check_hresult(picker->GetOptions(&options));
            winrt::check_hresult(picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR));
            auto result = picker->Show(owner); if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return; winrt::check_hresult(result);
            winrt::com_ptr<IShellItem> item; winrt::check_hresult(picker->GetResult(item.put()));
            PWSTR path = nullptr; winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
            struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{path};
            s->SelectedFolder = winrt::to_string(path); s->Folder.Text(path); s->Form();
        }
        catch (...) { s->Result.Text(Mile::WinRT::ToHResultError().message()); }
    });
    state->Refresh.Click([weak](auto const&, auto const&) -> winrt::fire_and_forget { if (auto s = weak.lock()) co_await s->Run(true); });
    state->Dialog.PrimaryButtonClick([weak](auto const&, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget
    { args.Cancel(true); auto deferral = args.GetDeferral(); if (auto s = weak.lock()) co_await s->Run(false); deferral.Complete(); });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Closed = true; s->Dialog.Hide(); } });
    co_await state->Run(true);
    auto result = Controls::ContentDialogResult::None;
    if (!state->Closed && anchor.IsLoaded()) result = co_await state->Dialog.ShowAsync();
    state->Closed = true;
    if (result == Controls::ContentDialogResult::Secondary && anchor.IsLoaded())
        co_await ShowHcsVolumeLeaseManager(anchor, owner, state->Execute);
}
} // namespace NanaBox
