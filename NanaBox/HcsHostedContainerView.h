// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerManagement.h"
#include "HcsHostedContainerStart.h"
#include "WcowSandboxManagement.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox::HostedSystems
{
inline wchar_t const* HcsHostedContainerViewText(wchar_t const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
}
inline std::string HcsHostedContainerViewText(char const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? winrt::to_string(chinese) : std::string(english);
}

inline std::string HcsHostedContainerViewLabel(std::string const& value)
{
    if(value == "Registered") return winrt::to_string(HcsHostedContainerViewText(L"Registered", L"已注册"));
    if(value == "Creating") return winrt::to_string(HcsHostedContainerViewText(L"Creating", L"正在创建"));
    if(value == "Created") return winrt::to_string(HcsHostedContainerViewText(L"Created", L"已创建"));
    if(value == "Starting") return winrt::to_string(HcsHostedContainerViewText(L"Starting", L"正在启动"));
    if(value == "Running") return winrt::to_string(HcsHostedContainerViewText(L"Running", L"正在运行"));
    if(value == "Stopping") return winrt::to_string(HcsHostedContainerViewText(L"Stopping", L"正在停止"));
    if(value == "Stopped") return winrt::to_string(HcsHostedContainerViewText(L"Stopped", L"已停止"));
    if(value == "Terminated") return winrt::to_string(HcsHostedContainerViewText(L"Terminated", L"已终止"));
    if(value == "Failed") return winrt::to_string(HcsHostedContainerViewText(L"Failed", L"失败"));
    if(value == "Unknown") return winrt::to_string(HcsHostedContainerViewText(L"Unknown", L"未知"));
    if(value == "Ready") return winrt::to_string(HcsHostedContainerViewText(L"Ready", L"就绪"));
    if(value == "Deleted") return winrt::to_string(HcsHostedContainerViewText(L"Deleted", L"已删除"));
    if(value == "ReadOnly") return winrt::to_string(HcsHostedContainerViewText(L"ReadOnly", L"只读"));
    if(value == "Writable") return winrt::to_string(HcsHostedContainerViewText(L"Writable", L"可写"));
    if(value == "Scratch") return winrt::to_string(HcsHostedContainerViewText(L"Scratch", L"临时磁盘"));
    if(value == "Active") return winrt::to_string(HcsHostedContainerViewText(L"Active", L"活动"));
    if(value == "Exited") return winrt::to_string(HcsHostedContainerViewText(L"Exited", L"已退出"));
    if(value == "Pending") return winrt::to_string(HcsHostedContainerViewText(L"Pending", L"等待中"));
    if(value == "Retained") return winrt::to_string(HcsHostedContainerViewText(L"Retained", L"已保留"));
    return value;
}

struct ParentChoice {std::string Name,NamespaceId;Selection Parent;};
struct SandboxChoice {std::string Id;std::vector<std::string> Layers;};
// Status evidence is guidance only. Keep this message allowlisted rather
// than displaying protected receipts, arbitrary text, or provider errors.
inline wchar_t const* HostedAttachmentGuidance(Json const& response)
{
    if (response.value("Success",false) && response.contains("HostedAttachment"))
    {
        auto const& attachment=response.at("HostedAttachment");
        auto const evidence=attachment.at("Evidence").get<std::string>();
        if (evidence=="CreationOutcomeUnverified") return HcsHostedContainerViewText(
            L"Create may still finish. Do not submit Create again. Inspect this container again before deciding what to do.",
            L"创建操作仍可能完成。请勿再次提交创建，先重新检查此容器。");
        if (evidence=="CleanupIncomplete") return HcsHostedContainerViewText(
            L"Guest storage cleanup is not verified. Keep the parent VM and storage in place. Review the retained operation before choosing Recover.",
            L"来宾存储清理尚未验证。请保留父虚拟机与存储，检查保留的操作后再决定是否恢复。");
        if (evidence=="ChildAbsentReleaseUnproven") return HcsHostedContainerViewText(
            L"The container was not found, but that does not prove guest storage was released. Do not remove its storage.",
            L"未找到容器，但这并不证明来宾存储已释放。请勿移除其存储。");
        if (evidence=="IntentUnsettled") return HcsHostedContainerViewText(
            L"A retained operation is unresolved. Inspect it before submitting another action.",
            L"仍有未解决的操作。提交其他操作前，请先检查保留的操作。");
        if (evidence=="ObservationConflict" || evidence=="BindingUnverified") return HcsHostedContainerViewText(
            L"The retained attachment could not be verified against the selected container. Do not remove storage or retry the operation based on this result.",
            L"无法核实保留的挂载记录与所选容器相符。请勿依据此结果移除存储或重试操作。");
        if (evidence=="ReleaseRecorded") return HcsHostedContainerViewText(
            L"A release is recorded for this container. This check made no changes.",
            L"已记录此容器的释放结果。此次检查未作任何更改。");
        if (evidence=="ChildPresent") return HcsHostedContainerViewText(
            L"The exact container was found. This check did not release storage.",
            L"已找到匹配的容器。此次检查未释放存储。");
        if (evidence=="NoCurrentAttachmentRecorded") return HcsHostedContainerViewText(
            L"No attachment is recorded for this container instance. This is not proof of release.",
            L"此容器实例没有挂载记录。这并不证明存储已释放。");
    }
    return HcsHostedContainerViewText(
        L"Hosted attachment evidence is unavailable. No release was verified by this check.",
        L"无法读取托管挂载证据。此次检查未验证任何释放结果。");
}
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
        C::TextBox Memory;C::TextBlock Status,AttachmentStatus;C::Button Run,Inspect;HostedView Data;bool Busy=false,Closed=false;
        static void Add(C::ComboBox const& box,std::string const& label)
        {C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(label)));box.Items().Append(item);}
        void Render()
        {
            Parents.Items().Clear();Sandboxes.Items().Clear();Containers.Items().Clear();
            for(auto const& p:Data.Parents)Add(Parents,p.Name+" | "+p.Parent.ManagedId);
            for(auto const& s:Data.Sandboxes)Add(Sandboxes,s.Id+" | "+std::to_string(s.Layers.size())+HcsHostedContainerViewText(" immutable layers", L" 个不可变层"));
            for(auto const& c:Data.Containers)Add(Containers,c.at("Id").get<std::string>()+" | "+HcsHostedContainerViewLabel(c.at("Phase").get<std::string>()));
            if(!Data.Parents.empty())Parents.SelectedIndex(0);if(!Data.Sandboxes.empty())Sandboxes.SelectedIndex(0);if(!Data.Containers.empty())Containers.SelectedIndex(0);
            Status.Text(winrt::to_hstring(std::to_string(Data.Parents.size())+HcsHostedContainerViewText(" owned WCOW parents available; ", L" 个可用的受管 WCOW 父虚拟机；")+std::to_string(Data.UnavailableParents)+HcsHostedContainerViewText(" unavailable (", L" 个不可用（")+
                std::to_string(Data.UnsupportedParents)+HcsHostedContainerViewText(" unsupported by required host APIs). Refresh after parent restart.", L" 个不受所需主机 API 支持）。父虚拟机重启后请刷新。")));
        }
        void Enable(bool value){for(auto const& child:Panel.Children())if(auto control=child.try_as<C::Control>())control.IsEnabled(value);}
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);state->Panel.MinWidth(440);
    C::TextBlock note;note.Text(HcsHostedContainerViewText(L"Hosted Windows containers use a running owned WCOW utility VM and a prepared WCOW sandbox. Stop dependent containers before changing their parent VM. Registrations remain available; explicitly rebind an inactive container after its original parent restarts.", L"托管 Windows 容器使用正在运行的受管 WCOW 实用虚拟机和已准备的 WCOW 沙盒。更改父虚拟机前请停止依赖它的容器。注册信息会保留；原父虚拟机重启后，请显式重新绑定未运行的容器。"));
    note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(note);
    for(auto name:{HcsHostedContainerViewText("Refresh", L"刷新"),HcsHostedContainerViewText("Register hosted container", L"注册托管容器"),HcsHostedContainerViewText("Create selected container", L"创建所选容器"),HcsHostedContainerViewText("Start selected container", L"启动所选容器"),HcsHostedContainerViewText("Stop selected container", L"停止所选容器"),HcsHostedContainerViewText("Terminate selected container", L"终止所选容器"),HcsHostedContainerViewText("Delete selected registration", L"删除所选注册信息"),HcsHostedContainerViewText("Recover retained operation", L"恢复保留的操作"),HcsHostedContainerViewText("Rebind inactive container to selected parent instance", L"将未运行容器重新绑定到所选父实例")})State::Add(state->Actions,name);
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Parents.Header(winrt::box_value(HcsHostedContainerViewText(L"Owned parent VM (verified inbox guest connection)", L"受管父虚拟机（已验证系统内置来宾连接）")));state->Panel.Children().Append(state->Parents);
    state->Sandboxes.Header(winrt::box_value(HcsHostedContainerViewText(L"Prepared unoccupied WCOW sandbox", L"已准备且未占用的 WCOW 沙盒")));state->Panel.Children().Append(state->Sandboxes);
    state->Memory.Header(winrt::box_value(HcsHostedContainerViewText(L"Container memory (MiB)", L"容器内存（MiB）")));state->Memory.Text(L"1024");state->Panel.Children().Append(state->Memory);
    state->Containers.Header(winrt::box_value(HcsHostedContainerViewText(L"Owned hosted container", L"受管的托管容器")));state->Panel.Children().Append(state->Containers);
    state->Inspect.Content(winrt::box_value(HcsHostedContainerViewText(L"Inspect selected container storage", L"检查所选容器的存储")));
    state->Panel.Children().Append(state->Inspect);
    state->AttachmentStatus.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
    state->Panel.Children().Append(state->AttachmentStatus);
    state->Run.Content(winrt::box_value(HcsHostedContainerViewText(L"Apply selected action", L"应用所选操作")));state->Panel.Children().Append(state->Run);
    state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    C::ScrollViewer scroll;scroll.Content(state->Panel);state->Dialog.Content(scroll);state->Dialog.Title(winrt::box_value(HcsHostedContainerViewText(L"Hosted Windows containers", L"托管 Windows 容器")));
    state->Dialog.CloseButtonText(HcsHostedContainerViewText(L"Close", L"关闭"));state->Dialog.XamlRoot(anchor.XamlRoot());std::weak_ptr<State> weak=state;
    state->Containers.SelectionChanged([weak](auto&&,auto&&)
    {if(auto s=weak.lock())s->AttachmentStatus.Text(L"");});
    auto inspect=[weak]() -> winrt::fire_and_forget
    {
        auto s=weak.lock();if(!s||s->Busy||s->Closed)co_return;
        auto index=s->Containers.SelectedIndex();
        if(index<0||static_cast<std::size_t>(index)>=s->Data.Containers.size())
        {
            s->AttachmentStatus.Text(HcsHostedContainerViewText(L"Select a hosted container to inspect.", L"请选择要检查的托管容器。"));
            co_return;
        }
        auto const& item=s->Data.Containers.at(index);
        Json request={{"Version",1},{"Action","HcsContainerStatus"},{"Id",item.at("Id")},{"ExpectedEpoch",item.at("Epoch")}};
        s->Busy=true;s->Enable(false);
        s->AttachmentStatus.Text(HcsHostedContainerViewText(L"Checking the selected container…", L"正在检查所选容器…"));
        winrt::apartment_context ui;co_await winrt::resume_background();
        auto text=HostedAttachmentGuidance(Json::object());
        try
        {
            auto result=HcsContainers::Execute(request);
            if(result.at("Container").at("Id")==request.at("Id")&&
                result.at("Container").at("Epoch")==request.at("ExpectedEpoch"))
                text=HostedAttachmentGuidance(result);
        }
        catch(...){}
        co_await ui;
        if(!s->Closed)
        {
            auto selected=s->Containers.SelectedIndex();
            if(selected>=0&&static_cast<std::size_t>(selected)<s->Data.Containers.size())
            {
                auto const& current=s->Data.Containers.at(selected);
                if(current.at("Id")==request.at("Id")&&current.at("Epoch")==request.at("ExpectedEpoch"))
                    s->AttachmentStatus.Text(text);
            }
            s->Enable(true);
        }
        s->Busy=false;
    };
    state->Inspect.Click([inspect](auto&&,auto&&){inspect();});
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
        catch(...){s->Status.Text(HcsHostedContainerViewText(L"Select an available parent, sandbox or container and review the memory value.", L"请选择可用的父虚拟机、沙盒或容器，并检查内存值。"));co_return;}
        s->Busy=true;s->Enable(false);s->AttachmentStatus.Text(L"");winrt::apartment_context ui;
        std::string startPreview;
        if(action==3)
        {
            s->AttachmentStatus.Text(HcsHostedContainerViewText(L"Checking current start state…", L"正在检查当前启动状态…"));
            auto preview=HostedStartPreview::Unverified;
            auto detail=HcsHostedContainerViewText(L"Could not verify the selected container. Refresh before trying again.", L"无法核实所选容器。请刷新后再试。");
            co_await winrt::resume_background();
            try
            {
                auto result=HcsContainers::Execute({{"Version",1},{"Action","HcsContainerStatus"},
                    {"Id",request.at("Id")},{"ExpectedEpoch",request.at("ExpectedEpoch")}});
                auto const& item=result.at("Container");
                if(result.value("Success",false)&&item.at("Id")==request.at("Id")&&item.at("Epoch")==request.at("ExpectedEpoch")&&
                    HcsLayers::Unsigned(result.at("Revision"))==HcsLayers::Unsigned(request.at("ExpectedRevision")))
                {
                    auto const& observed=result.at("Observation");
                    auto attachment=result.at("HostedAttachment").at("Evidence").get<std::string>();
                    preview=PreviewHostedStart(item.at("Phase").get<std::string>(),
                        observed.is_null()?std::string{}:observed.at("State").get<std::string>(),
                        observed.is_null(),attachment);
                    detail=HostedAttachmentGuidance(result);
                }
            }
            catch(...){}
            co_await ui;
            if(s->Closed){s->Busy=false;co_return;}
            auto selected=s->Containers.SelectedIndex();
            if(selected<0||static_cast<std::size_t>(selected)>=s->Data.Containers.size()||
                s->Data.Containers.at(selected).at("Id")!=request.at("Id")||
                s->Data.Containers.at(selected).at("Epoch")!=request.at("ExpectedEpoch"))
            {
                s->Busy=false;s->Enable(true);co_return;
            }
            if(preview==HostedStartPreview::AlreadyRunning||preview==HostedStartPreview::Unverified)
            {
                s->AttachmentStatus.Text(preview==HostedStartPreview::AlreadyRunning?
                    winrt::hstring(HcsHostedContainerViewText(L"The exact container is already running. No Start was submitted.", L"已核实该容器正在运行，未提交启动操作。")):
                    winrt::to_hstring(HcsHostedContainerViewText("Start was not submitted. ", L"未提交启动操作。")+winrt::to_string(detail)));
                s->Busy=false;s->Enable(true);co_return;
            }
            s->AttachmentStatus.Text(L"");
            startPreview=preview==HostedStartPreview::StartExisting?
                HcsHostedContainerViewText("\nPlan: Start the existing created container.", L"\n计划：启动已创建的容器。"):
                HcsHostedContainerViewText("\nPlan: Create a new container instance, then start it if creation is verified.", L"\n计划：创建新容器实例，确认创建成功后再启动。");
            startPreview+=HcsHostedContainerViewText("\nParent and storage are checked again before any change.", L"\n作出更改前将重新检查父虚拟机和存储。");
        }
        if(action)
        {
            auto description=HcsHostedContainerViewText("Apply ", L"应用 ")+request.at("Action").get<std::string>()+HcsHostedContainerViewText(" at catalog revision ", L"，目录修订版本：")+std::to_string(data.Revision);
            if(request.contains("Id"))description+=HcsHostedContainerViewText("\nContainer: ", L"\n容器：")+request.at("Id").get<std::string>();
            if(action==8)description+=HcsHostedContainerViewText("\nOriginal managed parent: ", L"\n原受管父虚拟机：")+request.at("Parent").at("ManagedId").get<std::string>()+
                HcsHostedContainerViewText("\nNew runtime: ", L"\n新运行时：")+request.at("Parent").at("ExpectedInstance").at("RuntimeId").get<std::string>();
            if(action==1)description+=HcsHostedContainerViewText("\nParent: ", L"\n父虚拟机：")+request.at("Configuration").at("Storage").at("Parent").at("ManagedId").get<std::string>()+
                HcsHostedContainerViewText("\nSandbox: ", L"\n沙盒：")+request.at("Configuration").at("Storage").at("SandboxId").get<std::string>();
            description+=startPreview;
            bool approved=false;try{approved=co_await ::NanaBox::ConfirmCheckpointAction(s->Run,
                winrt::to_hstring(description),HcsHostedContainerViewText(L"Apply hosted container action", L"应用托管容器操作"),action==5||action==6);}catch(...){}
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
        co_await ui;if(!s->Closed){if(refreshed){s->Data=std::move(*refreshed);s->Render();}if(!success)s->Status.Text(HcsHostedContainerViewText(L"The action is not fully verified. Inspect the selected container storage before retrying or choosing Recover.", L"操作尚未完全验证。请先检查所选容器的存储，再决定是否重试或恢复。"));s->Enable(true);}s->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& e){if(auto s=weak.lock())if(s->Busy)e.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto s=weak.lock())s->Closed=true;});apply();co_await state->Dialog.ShowAsync();
}
}
