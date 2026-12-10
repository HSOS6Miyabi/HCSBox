// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerOptionsManagement.h"
#include "CheckpointConfirmation.h"
#include "HcsContainerRegistryDevicesView.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <memory>
#include <ShObjIdl.h>

namespace NanaBox
{
inline wchar_t const* HcsContainerOptionsViewText(wchar_t const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english;
}
inline std::string HcsContainerOptionsViewText(char const* english, wchar_t const* chinese)
{
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? winrt::to_string(chinese) : std::string(english);
}

inline std::string HcsContainerOptionsViewLabel(std::string const& value)
{
    if(value == "Registered") return winrt::to_string(HcsContainerOptionsViewText(L"Registered", L"已注册"));
    if(value == "Creating") return winrt::to_string(HcsContainerOptionsViewText(L"Creating", L"正在创建"));
    if(value == "Created") return winrt::to_string(HcsContainerOptionsViewText(L"Created", L"已创建"));
    if(value == "Starting") return winrt::to_string(HcsContainerOptionsViewText(L"Starting", L"正在启动"));
    if(value == "Running") return winrt::to_string(HcsContainerOptionsViewText(L"Running", L"正在运行"));
    if(value == "Stopping") return winrt::to_string(HcsContainerOptionsViewText(L"Stopping", L"正在停止"));
    if(value == "Stopped") return winrt::to_string(HcsContainerOptionsViewText(L"Stopped", L"已停止"));
    if(value == "Terminated") return winrt::to_string(HcsContainerOptionsViewText(L"Terminated", L"已终止"));
    if(value == "Failed") return winrt::to_string(HcsContainerOptionsViewText(L"Failed", L"失败"));
    if(value == "Unknown") return winrt::to_string(HcsContainerOptionsViewText(L"Unknown", L"未知"));
    if(value == "Ready") return winrt::to_string(HcsContainerOptionsViewText(L"Ready", L"就绪"));
    if(value == "Deleted") return winrt::to_string(HcsContainerOptionsViewText(L"Deleted", L"已删除"));
    if(value == "ReadOnly") return winrt::to_string(HcsContainerOptionsViewText(L"ReadOnly", L"只读"));
    if(value == "Writable") return winrt::to_string(HcsContainerOptionsViewText(L"Writable", L"可写"));
    if(value == "Scratch") return winrt::to_string(HcsContainerOptionsViewText(L"Scratch", L"临时磁盘"));
    if(value == "Active") return winrt::to_string(HcsContainerOptionsViewText(L"Active", L"活动"));
    if(value == "Exited") return winrt::to_string(HcsContainerOptionsViewText(L"Exited", L"已退出"));
    if(value == "Pending") return winrt::to_string(HcsContainerOptionsViewText(L"Pending", L"等待中"));
    if(value == "Retained") return winrt::to_string(HcsContainerOptionsViewText(L"Retained", L"已保留"));
    return value;
}

inline winrt::Windows::Foundation::IAsyncAction ShowManagedContainerOptions(winrt::Windows::UI::Xaml::FrameworkElement anchor)
{
    namespace C=winrt::Windows::UI::Xaml::Controls;
    using namespace ::NanaBox::ContainerOptions;
    if(!anchor||!anchor.IsLoaded())co_return;
    struct State
    {
        C::ContentDialog Dialog;C::StackPanel Panel;C::ComboBox Actions,Containers,Scopes,Writable,CpuModeBox,Network,Socket;
        MappedResources Mappings;C::TextBox DirectoryDestination,PipePath,PipeDestination;C::ComboBox PipeExports;C::CheckBox DirectoryReadOnly;C::TextBlock MappingSummary,PipeDetails;C::Button PickDirectory,AddPipe,RemoveMapping,RegisterPipe;
        C::TextBox Memory,CpuValue,Dns,Services;C::CheckBox Unqualified,PowerShell;C::TextBlock Status,Endpoints;C::Button Run;
        std::shared_ptr<::NanaBox::ContainerExtras::Editor> Extras;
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
            if(Extras)Extras->Enable(enabled);
            CpuValue.IsEnabled(enabled&&CpuModeBox.SelectedIndex()>0);Dns.IsEnabled(enabled&&Network.SelectedIndex()>0);Unqualified.IsEnabled(enabled&&Network.SelectedIndex()>0);
            Services.IsEnabled(enabled&&Socket.SelectedIndex()>0);PowerShell.IsEnabled(enabled&&Socket.SelectedIndex()==2);
        }
        void Add(C::ComboBox const& box,std::string const& text){C::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(text)));box.Items().Append(item);}
        void NetworkDescription()
        {
            auto selected=Network.SelectedIndex();Endpoints.Text(selected>0?winrt::to_hstring(HcsContainerOptionsViewText("Complete owned endpoint membership: ", L"完整的受管终结点成员：")+Join(Data.Networks.at(selected-1).Endpoints)):
                selected==0?HcsContainerOptionsViewText(L"No HCN namespace or endpoint is selected.", L"未选择 HCN 命名空间或终结点。"):HcsContainerOptionsViewText(L"The configured network is unavailable; refresh or explicitly select another configuration.", L"配置的网络不可用；请刷新或明确选择其他配置。"));
        }
        Options Form()const
        {
            Options result;auto mode=CpuModeBox.SelectedIndex();Require(mode>=0&&mode<=3,"Select a CPU mode");result.Cpu.Mode=static_cast<::NanaBox::ContainerOptions::CpuMode>(mode);
            result.Cpu.Value=mode?Decimal(CpuValue.Text(),65535):0;
            auto network=Network.SelectedIndex();Require(network>=0,"Configured networking is unavailable; select explicitly");
            if(network>0){auto const& row=Data.Networks.at(network-1);result.Network=Networking{row.Id,row.Endpoints,List(Dns.Text()),Checked(Unqualified)};}
            auto socket=Socket.SelectedIndex();Require(socket>=0&&socket<=2,"Select a socket access profile");
            if(socket)result.Socket=HvSocket{socket==1?SocketAcl::SystemOnly:SocketAcl::AdministratorsAndSystem,List(Services.Text()),Checked(PowerShell)};
            result.Mappings=Mappings;result.Extras=Extras->Read();Validate(result);return result;
        }
        void LoadOptions()
        {
            auto index=Containers.SelectedIndex();if(index<0)return;auto const& value=Data.Containers.at(index).Configuration.Options;
            Extras->Load(value.Extras);
            CpuModeBox.SelectedIndex(static_cast<int>(value.Cpu.Mode));CpuValue.Text(winrt::to_hstring(std::to_string(value.Cpu.Value)));
            Network.SelectedIndex(0);Dns.Text(L"");Unqualified.IsChecked(false);
            if(value.Network)
            {
                Network.SelectedIndex(-1);for(std::size_t i=0;i<Data.Networks.size();++i)if(Data.Networks[i].Id==Guid(value.Network->NamespaceId))Network.SelectedIndex(static_cast<int>(i+1));
                Dns.Text(winrt::to_hstring(Join(value.Network->DnsSearchList)));Unqualified.IsChecked(value.Network->AllowUnqualifiedDnsQuery);
            }
            Socket.SelectedIndex(0);Services.Text(L"");PowerShell.IsChecked(false);
            if(value.Socket){Socket.SelectedIndex(value.Socket->Acl==SocketAcl::SystemOnly?1:2);Services.Text(winrt::to_hstring(Join(value.Socket->ServiceIds)));PowerShell.IsChecked(value.Socket->EnablePowerShellDirect);}
            Mappings=value.Mappings;RenderMappings();NetworkDescription();
        }
        void RenderMappings()
        {
            std::string text;for(auto const& row:Mappings.Directories)text+=HcsContainerOptionsViewText("Directory: ", L"目录：")+row.HostPath+" -> "+row.ContainerPath+(row.ReadOnly?HcsContainerOptionsViewText(" (read only)\n", L"（只读）\n"):HcsContainerOptionsViewText(" (read/write)\n", L"（读写）\n"));
            for(auto const& row:Mappings.Pipes)text+=HcsContainerOptionsViewText("Public pipe export: ", L"公共管道导出：")+row.ExportId+" -> "+row.ContainerPipeName+"\n";
            MappingSummary.Text(winrt::to_hstring(text.empty()?HcsContainerOptionsViewText("No mapped resources selected.", L"未选择映射资源。"):text));
        }
        void Render()
        {
            Containers.Items().Clear();Scopes.Items().Clear();Writable.Items().Clear();Network.Items().Clear();
            for(auto const& row:Data.Containers)Add(Containers,row.Key.Id+" | "+HcsContainerOptionsViewLabel(row.Phase));
            for(auto const& row:Data.ComputeNamespaces)Add(Scopes,row.second+" | "+row.first);
            for(auto const& row:Data.WritableLayers)Add(Writable,row.Id+" | "+std::to_string(row.Parents.size())+HcsContainerOptionsViewText(" parent layers", L" 个父层"));
            Add(Network,HcsContainerOptionsViewText("No networking configuration", L"不配置网络"));for(auto const& row:Data.Networks)Add(Network,row.Id+" | "+std::to_string(row.Endpoints.size())+HcsContainerOptionsViewText(" owned endpoints", L" 个受管终结点")+(row.Occupied?HcsContainerOptionsViewText(" | existing consumer", L" | 已有使用者"):""));
            if(!Data.Containers.empty())Containers.SelectedIndex(0);if(!Data.ComputeNamespaces.empty())Scopes.SelectedIndex(0);if(!Data.WritableLayers.empty())Writable.SelectedIndex(0);
            PipeExports.Items().Clear();for(auto const& row:Data.PipeExports)Add(PipeExports,row.at("HostPath").get<std::string>());
            if(!Data.PipeExports.empty())PipeExports.SelectedIndex(0);
            Extras->ChoicesFrom(Data.Devices,Data.DeviceInventoryStatus);Network.SelectedIndex(0);LoadOptions();Ready=true;
            Status.Text(Data.Host.BasicQueryVerified&&Data.Host.Schema21&&Data.Host.ScopedApi?
                Data.HcnInventoryVerified?HcsContainerOptionsViewText(L"Native schema 2.1 verified. Select prepared owned resources; network selections reserve the complete namespace.", L"已验证原生架构 2.1。请选择已准备的受管资源；选择网络将保留整个命名空间。"):HcsContainerOptionsViewText(L"Schema 2.1 verified; HCN inventory is unavailable. Existing unavailable network selections remain blocked.", L"已验证架构 2.1；HCN 清单不可用。已有的不可用网络选项仍被阻止。"):
                HcsContainerOptionsViewText(L"Native container option support is unverified or unavailable. No new option support is assumed from the OS version alone.", L"原生容器选项支持尚未验证或不可用。不会仅根据操作系统版本推断支持新选项。"));
        }
    };
    auto state=std::make_shared<State>();state->Panel.Spacing(8);state->Panel.MinWidth(430);
    C::TextBlock explanation;explanation.Text(HcsContainerOptionsViewText(L"Manage process-isolated Windows containers. CPU maximum is in 1/100 percent; weight is relative. HCS compute namespaces and HCN network namespaces are separate resources. Socket access is limited to SYSTEM or SYSTEM and local administrators.", L"管理进程隔离的 Windows 容器。CPU 上限以百分之一百分比为单位；权重为相对值。HCS 计算命名空间与 HCN 网络命名空间是不同资源。套接字访问仅限 SYSTEM，或 SYSTEM 和本地管理员。"));
    explanation.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(explanation);
    for(auto label:{HcsContainerOptionsViewText(L"Refresh", L"刷新"),HcsContainerOptionsViewText(L"Register prepared container", L"注册已准备的容器"),HcsContainerOptionsViewText(L"Apply options to selected inactive container", L"将选项应用于所选未运行容器"),HcsContainerOptionsViewText(L"Create selected container", L"创建所选容器"),HcsContainerOptionsViewText(L"Start selected container", L"启动所选容器"),HcsContainerOptionsViewText(L"Stop selected container", L"停止所选容器"),HcsContainerOptionsViewText(L"Terminate selected container", L"终止所选容器"),HcsContainerOptionsViewText(L"Delete selected registration", L"删除所选注册信息"),HcsContainerOptionsViewText(L"Recover retained operation", L"恢复保留的操作")})
        state->Add(state->Actions,winrt::to_string(label));
    state->Actions.SelectedIndex(0);state->Panel.Children().Append(state->Actions);
    state->Containers.Header(winrt::box_value(HcsContainerOptionsViewText(L"Owned container", L"受管容器")));state->Panel.Children().Append(state->Containers);
    state->Scopes.Header(winrt::box_value(HcsContainerOptionsViewText(L"HCS compute namespace for registration", L"用于注册的 HCS 计算命名空间")));state->Panel.Children().Append(state->Scopes);
    state->Writable.Header(winrt::box_value(HcsContainerOptionsViewText(L"Prepared writable layer (its immutable parents are retained)", L"已准备的可写层（保留其不可变父层）")));state->Panel.Children().Append(state->Writable);
    state->Memory.Header(winrt::box_value(HcsContainerOptionsViewText(L"Memory for registration (MiB)", L"注册时的内存（MiB）")));state->Memory.Text(L"1024");state->Panel.Children().Append(state->Memory);
    for(auto mode:{HcsContainerOptionsViewText("Default", L"默认"),HcsContainerOptionsViewText("Count", L"数量"),HcsContainerOptionsViewText("Maximum", L"上限"),HcsContainerOptionsViewText("Weight", L"权重")})state->Add(state->CpuModeBox,mode);
    state->CpuModeBox.Header(winrt::box_value(HcsContainerOptionsViewText(L"CPU limit mode (mutually exclusive)", L"CPU 限制模式（互斥）")));state->CpuModeBox.SelectedIndex(0);state->Panel.Children().Append(state->CpuModeBox);
    state->CpuValue.Header(winrt::box_value(HcsContainerOptionsViewText(L"CPU value (maximum/weight: 0–10000)", L"CPU 数值（上限/权重：0–10000）")));state->CpuValue.Text(L"0");state->Panel.Children().Append(state->CpuValue);
    state->Network.Header(winrt::box_value(HcsContainerOptionsViewText(L"Owned HCN host namespace with prepared endpoints", L"包含已准备终结点的受管 HCN 主机命名空间")));state->Panel.Children().Append(state->Network);state->Panel.Children().Append(state->Endpoints);
    state->Endpoints.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
    state->Dns.Header(winrt::box_value(HcsContainerOptionsViewText(L"DNS search suffixes, separated by commas", L"DNS 搜索后缀，以逗号分隔")));state->Panel.Children().Append(state->Dns);
    state->Unqualified.Content(winrt::box_value(HcsContainerOptionsViewText(L"Allow unqualified DNS queries", L"允许非限定 DNS 查询")));state->Panel.Children().Append(state->Unqualified);
    for(auto profile:{HcsContainerOptionsViewText("No socket configuration", L"不配置套接字"),HcsContainerOptionsViewText("SYSTEM only", L"仅 SYSTEM"),HcsContainerOptionsViewText("SYSTEM and local administrators", L"SYSTEM 和本地管理员")})state->Add(state->Socket,profile);
    state->Socket.Header(winrt::box_value(HcsContainerOptionsViewText(L"Hyper-V socket access", L"Hyper-V 套接字访问")));state->Socket.SelectedIndex(0);state->Panel.Children().Append(state->Socket);
    state->Services.Header(winrt::box_value(HcsContainerOptionsViewText(L"Socket service GUIDs, separated by commas", L"套接字服务 GUID，以逗号分隔")));state->Panel.Children().Append(state->Services);
    state->PowerShell.Content(winrt::box_value(HcsContainerOptionsViewText(L"Enable PowerShell Direct with administrator access", L"启用具有管理员访问权限的 PowerShell Direct")));state->Panel.Children().Append(state->PowerShell);
    C::TextBlock mappingNote;mappingNote.Text(HcsContainerOptionsViewText(L"Mapped resources apply to process-isolated containers. Choose an existing data directory and container destination. System, application, settings, internal-layer and reparse paths are refused. Read/write allows container changes to host data. Pipes require explicit registration of an existing caller-owned local provider; a dedicated NanaBox.PublicExport.GUID provider is preferred. Private administration/runtime/filesystem pipes and system service providers are excluded. Probes connect and close without data. The provider process must stay alive; a name-based HCS mapping cannot prove that it never replaces a pipe instance.", L"映射资源适用于进程隔离容器。请选择现有数据目录和容器目标路径。不接受系统、应用、设置、内部层及重解析路径。读写权限允许容器更改主机数据。管道需要显式注册调用者拥有的现有本地提供程序；建议使用专用的 NanaBox.PublicExport.GUID 提供程序。不接受私有管理、运行时、文件系统管道和系统服务提供程序。探测仅连接并关闭，不传输数据。提供程序进程必须持续运行；基于名称的 HCS 映射无法保证管道实例始终未被替换。"));mappingNote.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(mappingNote);
    state->DirectoryDestination.Header(winrt::box_value(HcsContainerOptionsViewText(LR"(Container directory destination, for example C:\SharedData)", LR"(容器目录目标，例如 C:\SharedData)")));state->DirectoryDestination.Text(LR"(C:\SharedData)");state->Panel.Children().Append(state->DirectoryDestination);
    state->DirectoryReadOnly.Content(winrt::box_value(HcsContainerOptionsViewText(L"Read only host directory", L"只读主机目录")));state->DirectoryReadOnly.IsChecked(true);state->Panel.Children().Append(state->DirectoryReadOnly);
    state->PickDirectory.Content(winrt::box_value(HcsContainerOptionsViewText(L"Choose and add host data directory", L"选择并添加主机数据目录")));state->Panel.Children().Append(state->PickDirectory);
    state->PipePath.Header(winrt::box_value(HcsContainerOptionsViewText(LR"(Existing local provider: \\.\pipe\MyApp (dedicated NanaBox.PublicExport.GUID preferred))", LR"(现有本地提供程序：\\.\pipe\MyApp（建议使用专用 NanaBox.PublicExport.GUID）)")));state->Panel.Children().Append(state->PipePath);
    state->RegisterPipe.Content(winrt::box_value(HcsContainerOptionsViewText(L"Register this public pipe export for my account", L"为我的账户注册此公共管道导出")));state->Panel.Children().Append(state->RegisterPipe);
    state->PipeExports.Header(winrt::box_value(HcsContainerOptionsViewText(L"My verified local pipe export registrations", L"我已验证的本地管道导出注册")));state->Panel.Children().Append(state->PipeExports);
    state->PipeDetails.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->PipeDetails);
    state->PipeDestination.Header(winrt::box_value(HcsContainerOptionsViewText(L"Container pipe name, without path prefix", L"容器管道名称，不含路径前缀")));state->Panel.Children().Append(state->PipeDestination);
    state->AddPipe.Content(winrt::box_value(HcsContainerOptionsViewText(L"Add selected public export mapping", L"添加所选公共导出映射")));state->Panel.Children().Append(state->AddPipe);
    state->MappingSummary.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->MappingSummary);
    state->RemoveMapping.Content(winrt::box_value(HcsContainerOptionsViewText(L"Remove last selected mapping (pipes first)", L"移除最后选择的映射（优先管道）")));state->Panel.Children().Append(state->RemoveMapping);
    state->Extras=::NanaBox::ContainerExtras::Editor::Create();state->Panel.Children().Append(state->Extras->Root);
    state->Run.Content(winrt::box_value(HcsContainerOptionsViewText(L"Apply selected action", L"应用所选操作")));state->Panel.Children().Append(state->Run);state->Status.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);state->Panel.Children().Append(state->Status);
    C::ScrollViewer scroll;scroll.MaxHeight(640);scroll.Content(state->Panel);state->Dialog.Content(scroll);state->Dialog.Title(winrt::box_value(HcsContainerOptionsViewText(L"Managed Windows containers", L"受管 Windows 容器")));
    state->Dialog.CloseButtonText(HcsContainerOptionsViewText(L"Close", L"关闭"));state->Dialog.DefaultButton(C::ContentDialogButton::Close);state->Dialog.XamlRoot(anchor.XamlRoot());
    std::weak_ptr<State> weak=state;
    state->Containers.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock())if(!s->Busy)s->LoadOptions();});
    state->Network.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock()){s->NetworkDescription();s->Enable(!s->Busy);}});
    state->CpuModeBox.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock())s->Enable(!s->Busy);});
    state->Socket.SelectionChanged([weak](auto&&,auto&&){if(auto s=weak.lock()){if(s->Socket.SelectedIndex()!=2)s->PowerShell.IsChecked(false);s->Enable(!s->Busy);}});
    state->PipeExports.SelectionChanged([weak](auto&&,auto&&)
    {
        auto s=weak.lock();if(!s)return;auto selected=s->PipeExports.SelectedIndex();
        if(selected<0||static_cast<std::size_t>(selected)>=s->Data.PipeExports.size()){s->PipeDetails.Text(HcsContainerOptionsViewText(L"No local pipe receipt selected.", L"未选择本地管道凭据。"));return;}
        auto const& row=s->Data.PipeExports.at(selected);
        s->PipeDetails.Text(winrt::to_hstring(HcsContainerOptionsViewText("Registered endpoint: ", L"已注册终结点：")+row.at("HostPath").get<std::string>()+HcsContainerOptionsViewText("\nOwner: ", L"\n所有者：")+row.at("OwnerSid").get<std::string>()+HcsContainerOptionsViewText("\nVerified server PID: ", L"\n已验证服务进程 PID：")+std::to_string(Unsigned(row.at("ServerPid"),UINT32_MAX))+HcsContainerOptionsViewText("; creation stamp: ", L"；创建时间戳：")+row.at("ServerCreationTime").get<std::string>()+HcsContainerOptionsViewText("\nSaved registration receipt. Provider identity and ACL are checked again before native create or start. The process receipt does not pin a named pipe instance.", L"\n已保存注册凭据。原生创建或启动前将再次验证提供程序身份和 ACL。进程凭据不会固定命名管道实例。")));
    });
    state->PickDirectory.Click([weak](auto&&,auto&&)
    {
        auto s=weak.lock();if(!s||s->Busy||s->Closed)return;
        try
        {
            auto destination=winrt::to_string(s->DirectoryDestination.Text());MappingPath(destination);
            winrt::com_ptr<IFileOpenDialog> picker;winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(picker.put())));
            DWORD flags=0;winrt::check_hresult(picker->GetOptions(&flags));winrt::check_hresult(picker->SetOptions(flags|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR|FOS_DONTADDTORECENT));
            auto result=picker->Show(::GetActiveWindow());if(result==HRESULT_FROM_WIN32(ERROR_CANCELLED))return;winrt::check_hresult(result);
            winrt::com_ptr<IShellItem> item;winrt::check_hresult(picker->GetResult(item.put()));PWSTR raw=nullptr;winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH,&raw));struct Free{PWSTR P;~Free(){::CoTaskMemFree(P);}}free{raw};
            auto next=s->Mappings;next.Directories.push_back(SelectMappedDirectory(winrt::to_string(raw),destination,State::Checked(s->DirectoryReadOnly)));ValidateMappings(next);s->Mappings=std::move(next);s->RenderMappings();
        }
        catch(...){s->Status.Text(HcsContainerOptionsViewText(L"This directory or destination is unavailable, protected, overlapping, or outside your access. Choose another ordinary data directory.", L"此目录或目标不可用、受保护、存在重叠或超出访问权限。请选择其他普通数据目录。"));}
    });
    state->AddPipe.Click([weak](auto&&,auto&&)
    {
        auto s=weak.lock();if(!s||s->Busy||s->Closed)return;try
        {
            auto selected=s->PipeExports.SelectedIndex();Require(selected>=0&&static_cast<std::size_t>(selected)<s->Data.PipeExports.size(),"Select your public export");
            auto next=s->Mappings;next.Pipes.push_back({Guid(s->Data.PipeExports.at(selected).at("Id")),winrt::to_string(s->PipeDestination.Text())});ValidateMappings(next);s->Mappings=std::move(next);s->RenderMappings();
        }
        catch(...){s->Status.Text(HcsContainerOptionsViewText(L"Select a registered public export and a unique simple container pipe name.", L"请选择已注册的公共导出，并输入唯一的简单容器管道名称。"));}
    });
    state->RemoveMapping.Click([weak](auto&&,auto&&){auto s=weak.lock();if(!s||s->Busy||s->Closed)return;if(!s->Mappings.Pipes.empty())s->Mappings.Pipes.pop_back();else if(!s->Mappings.Directories.empty())s->Mappings.Directories.pop_back();s->RenderMappings();});
    state->RegisterPipe.Click([weak](auto&&,auto&&)->winrt::fire_and_forget
    {
        auto s=weak.lock();if(!s||s->Busy||s->Closed||!s->Ready)co_return;std::string path;
        try{path=PublicExportPath(winrt::to_string(s->PipePath.Text()));}catch(...){s->Status.Text(HcsContainerOptionsViewText(L"Enter a local named pipe path. Private NanaBox, system and control endpoints are not accepted.", L"请输入本地命名管道路径。不接受 NanaBox 私有、系统和控制终结点。"));co_return;}
        auto revision=s->Data.PipeExportRevision;s->Busy=true;s->Enable(false);winrt::apartment_context ui;co_await winrt::resume_background();bool success=false;Json exports;std::uint64_t nextRevision=0;
        try
        {
            HcsLayers::Store store;RegisterPublicPipeExport(store,path,revision);auto data=ReadPipeExports(store);exports=Json::array();auto owner=MappingCaller();for(auto const& row:data.at("Exports"))if(row.at("OwnerSid")==owner)exports.push_back(row);nextRevision=Unsigned(data.at("Revision"),UINT64_MAX);success=true;
        }
        catch(...){}
        co_await ui;if(!s->Closed){if(success){s->Data.PipeExports=std::move(exports);s->Data.PipeExportRevision=nextRevision;s->PipeExports.Items().Clear();for(auto const& row:s->Data.PipeExports)s->Add(s->PipeExports,row.at("HostPath").get<std::string>());s->PipeExports.SelectedIndex(static_cast<int>(s->Data.PipeExports.size()-1));s->Status.Text(HcsContainerOptionsViewText(L"Local pipe owner, ACL and provider process verified and registered for your account. Review the receipt, choose its container name and add the mapping before applying options.", L"已验证本地管道所有者、ACL 和提供程序进程，并为您的账户注册。应用选项前请检查凭据、选择容器名称并添加映射。"));}else s->Status.Text(HcsContainerOptionsViewText(L"Public export identity, ownership or restricted ACL could not be verified. Refresh before retrying.", L"无法验证公共导出身份、所有权或受限 ACL。请刷新后重试。"));s->Busy=false;s->Enable(true);}
    });
    auto apply=[weak]() -> winrt::fire_and_forget
    {
        auto s=weak.lock();if(!s||s->Closed||s->Busy)co_return;auto action=s->Actions.SelectedIndex();auto selected=s->Containers.SelectedIndex();auto snapshot=s->Data;
        Options options;std::string scope,writable;std::uint64_t memory=0;
        try
        {
            if(action){Require(s->Ready,"Refresh the view first");if(action==1||action==2){options=s->Form();RequireSupported(options,snapshot.Host);}
                if(action==1){Require(s->Scopes.SelectedIndex()>=0&&s->Writable.SelectedIndex()>=0,"Select prepared registration resources");scope=snapshot.ComputeNamespaces.at(s->Scopes.SelectedIndex()).first;writable=snapshot.WritableLayers.at(s->Writable.SelectedIndex()).Id;memory=State::Decimal(s->Memory.Text(),1048576);}
                else Require(selected>=0&&static_cast<std::size_t>(selected)<snapshot.Containers.size(),"Select an owned container");}
        }
        catch(winrt::hresult_error const& error){s->Status.Text(error.message());co_return;}
        catch(std::exception const& error){s->Status.Text(winrt::to_hstring(error.what()));co_return;}
        catch(...){s->Status.Text(HcsContainerOptionsViewText(L"Review the typed fields and refresh any unavailable resource selection.", L"请检查输入字段，并刷新不可用的资源选项。"));co_return;}
        s->Busy=true;s->Enable(false);winrt::apartment_context ui;
        if(action)
        {
            auto description=action==1?HcsContainerOptionsViewText("Register in compute namespace ", L"注册到计算命名空间 ")+scope+HcsContainerOptionsViewText(" using writable layer ", L"，使用可写层 ")+writable:
                HcsContainerOptionsViewText("Container: ", L"容器：")+snapshot.Containers.at(selected).Key.Id+HcsContainerOptionsViewText("\nEpoch: ", L"\n纪元：")+snapshot.Containers.at(selected).Key.Epoch;
            description+=HcsContainerOptionsViewText("\nCatalog revision: ", L"\n目录修订版本：")+std::to_string(snapshot.Revision);bool approved=false;
            try{approved=co_await ::NanaBox::ConfirmCheckpointAction(s->Run,winrt::to_hstring(description),HcsContainerOptionsViewText(L"Apply selected container action", L"应用所选容器操作"),action==6||action==7);}catch(...){}
            if(!approved||s->Closed){s->Busy=false;if(!s->Closed){s->Enable(true);s->Status.Text(HcsContainerOptionsViewText(L"Action cancelled. No request was submitted.", L"操作已取消，未提交请求。"));}co_return;}
        }
        co_await winrt::resume_background();bool success=false;std::string failure;std::optional<::NanaBox::ContainerOptions::View> updated;
        try
        {
            if(action==1)::NanaBox::ContainerOptions::Register(snapshot,scope,writable,memory,options);
            else if(action==2)Configure(snapshot.Containers.at(selected).Key,options,ContainerDevices::Requested(options.Extras)?std::optional<Json>(ContainerDevices::Capture(options.Extras,ContainerDevices::SnapshotOperations(snapshot.Devices))):std::nullopt);
            else if(action>=3&&action<=8)Control(snapshot.Containers.at(selected),action==3?Lifecycle::Create:action==4?Lifecycle::Start:action==5?Lifecycle::Stop:action==6?Lifecycle::Terminate:action==7?Lifecycle::Delete:Lifecycle::Recover);
            else if(action!=0)throw std::runtime_error("Unknown container action");
            success=true;
        }
        catch(winrt::hresult_error const& error){failure=winrt::to_string(error.message());}
        catch(std::exception const& error){failure=error.what();}catch(...){}
        try{updated=ReadView();}catch(...){}
        co_await ui;if(!s->Closed)
        {
            if(updated){s->Data=std::move(*updated);s->Render();}else s->Ready=false;
            if(!success||!updated)s->Status.Text(HcsContainerOptionsViewText(L"The action could not be fully verified. Refresh and explicitly recover retained ownership before retrying.", L"无法完全验证操作。请刷新并显式恢复保留的所有权，然后重试。"));
            if(!failure.empty())s->Status.Text(winrt::to_hstring(failure));
            s->Enable(true);
        }
        s->Busy=false;
    };
    state->Run.Click([apply](auto&&,auto&&){apply();});
    state->Dialog.Closing([weak](auto&&,C::ContentDialogClosingEventArgs const& e){if(auto s=weak.lock())if(s->Busy)e.Cancel(true);});
    state->Dialog.Closed([weak](auto&&,auto&&){if(auto s=weak.lock())s->Closed=true;});apply();co_await state->Dialog.ShowAsync();
}
}
