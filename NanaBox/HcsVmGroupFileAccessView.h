// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceIdentity.h"
#include <sddl.h>
#include <functional>
#include <memory>
#include <vector>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsVmGroupFileAccessManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
    if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!execute)co_return;
    struct State
    {
        Controls::ContentDialog Dialog;Controls::ComboBox Files,Action;Controls::TextBox Source;
        Controls::TextBlock Review,Result;Controls::CheckBox Confirm;Controls::Button Refresh;
        Json Catalog=Json::object(),Pending=Json();std::function<Json(Json const&)> Execute;
        std::string Owner;bool Busy=false,Closed=false,Chinese=false,NativeAvailable=false;
        std::wstring Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
        bool Confirmed()const { auto checked=Confirm.IsChecked(); return checked && checked.Value(); }
        std::string Operation()const
        {return winrt::to_string(winrt::unbox_value<winrt::hstring>(Action.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
        Json Selected()const
        {auto i=Files.SelectedIndex();return i>=0&&Catalog.contains("Files")&&static_cast<size_t>(i)<Catalog.at("Files").size()?Catalog.at("Files").at(i):Json();}
        Json Request(std::string action)const
        {return {{"Version",1},{"Action",action},{"OwnerSid",Owner},{"Scope","HostVirtualMachineGroup"}};}
        void Invalidate()
        {Pending=Json();Confirm.IsChecked(false);Review.Text(L"");Form();}
        void Form()
        {
            if(Closed)return;auto action=Operation();bool create=action=="HcsVmGroupFileAccessCreateFile",inspect=action=="HcsVmGroupFileAccessInspect";
            Source.Visibility(create?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);
            Files.IsEnabled(!Busy);Action.IsEnabled(!Busy);Source.IsEnabled(!Busy);Refresh.IsEnabled(!Busy);Confirm.IsEnabled(!Busy&&!Pending.is_null());
            Dialog.PrimaryButtonText(inspect?Text(L"Inspect selected file",L"检查所选文件"):Pending.is_null()?Text(L"Review operation",L"审查操作"):Text(L"Execute reviewed operation",L"执行已审查操作"));
            Dialog.IsPrimaryButtonEnabled(!Busy&&(Pending.is_null()?(Catalog.contains("Revision")&&(create?!Source.Text().empty():((inspect||NativeAvailable)&&!Selected().is_null()))):Confirmed()));
        }
        void Fill(Json catalog)
        {
            if(!catalog.value("Success",false)||!catalog.at("Files").is_array()||catalog.at("Files").size()>32)throw winrt::hresult_invalid_argument();
            auto old=Selected();auto previous=old.is_null()?std::string():old.at("Id").get<std::string>();Catalog=std::move(catalog);
            Files.Items().Clear();int selected=-1,index=0;
            for(auto const& file:Catalog.at("Files"))
            {
                Controls::ComboBoxItem item;item.Content(winrt::box_value(winrt::to_hstring(file.at("FilePath").get<std::string>()+" · "+file.at("Phase").get<std::string>())));
                Files.Items().Append(item);if(file.at("Id")==previous)selected=index;++index;
            }
            Files.SelectedIndex(selected);Invalidate();
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool refresh)
        {
            if(Busy||Closed)co_return;Busy=true;Form();winrt::apartment_context ui;winrt::hstring failure;
            try
            {
                auto action=Operation();bool create=action=="HcsVmGroupFileAccessCreateFile";
                auto selected=Selected();auto source=winrt::to_string(Source.Text());auto revision=Catalog.value("Revision",Json());
                bool submit=!refresh&&!Pending.is_null();
                if(submit&&!Confirmed())throw winrt::hresult_invalid_argument();
                auto pending=Pending;Invalidate();
                co_await winrt::resume_background();
                if(refresh)
                {
                    auto capabilities=Execute(Json{{"Version",1},{"Action","HcsVmGroupFileAccessCapabilities"}});
                    if(!capabilities.value("Success",false))throw winrt::hresult_error(E_FAIL);
                    auto catalog=Execute(Request("HcsVmGroupFileAccessJournal"));co_await ui;
                    if(!Closed){NativeAvailable=capabilities.value("NativeApisAvailable",false);Fill(catalog);Result.Text(winrt::to_hstring(Json{{"Capabilities",capabilities},{"Journal",catalog}}.dump(2)));}
                }
                else if(submit)
                {
                    // Consume the reviewed request exactly once. Failed or uncertain
                    // operations require a new explicit review; never auto-retry.
                    auto result=Execute(pending);co_await ui;
                    if(!Closed){Catalog=Json::object();Result.Text(winrt::to_hstring(result.dump(2)));Review.Text(Text(L"Refresh the journal before another operation.",L"再次操作前请刷新日志。"));}
                }
                else if(action=="HcsVmGroupFileAccessInspect")
                {
                    auto request=Request(action);request["Id"]=selected.at("Id");auto result=Execute(request);co_await ui;
                    if(!Closed)Result.Text(winrt::to_hstring(result.dump(2)));
                }
                else
                {
                    auto request=Request(action);request["RequestId"]=HcsNamespaceIdentity::NewKernelId();
                    request["ExpectedRevision"]=revision;request["Confirmed"]=true;
                    std::string path=source;
                    if(create)request["SourceFilePath"]=source;
                    else
                    {
                        auto inspection=Request("HcsVmGroupFileAccessInspect");inspection["Id"]=selected.at("Id");auto observed=Execute(inspection);
                        if(!observed.value("Success",false)||!observed.value("MatchesRecorded",false)||observed.at("Revision")!=revision)
                            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                        auto phase=observed.at("File").at("Phase");
                        if((action=="HcsGrantVmGroupAccess"&&phase!="Private")||(action=="HcsRevokeVmGroupAccess"&&phase!="Granted"))
                            throw winrt::hresult_invalid_argument(L"Only proven private files or owned grants may transition.");
                        request["Id"]=selected.at("Id");request["ExpectedFileIdentity"]=observed.at("ObservedIdentity").at("Identity");
                        request["ExpectedAclFingerprint"]=observed.at("ObservedAclFingerprint");path=observed.at("File").at("FilePath").get<std::string>();
                    }
                    co_await ui;if(!Closed)
                    {
                        Pending=std::move(request);
                        Review.Text(Text(L"Scope: all virtual machines on this host (S-1-5-83-0).\nAccess: read only.\nOperation: ",L"范围：此宿主上的所有虚拟机（S-1-5-83-0）。\n访问：只读。\n操作：")+
                            std::wstring(winrt::to_hstring(action).c_str())+Text(L"\nFile: ",L"\n文件：")+std::wstring(winrt::to_hstring(path).c_str())+
                            (create?Text(L"\nCreates a private managed copy; review its resulting catalog path before granting access.",L"\n创建专用受管副本；授权前请重新审查生成的目录路径。"):
                                Text(L"\nThe reviewed file identity and ACL must still match at execution.",L"\n执行时文件身份和 ACL 必须仍与本次审查一致。")));
                    }
                }
            }
            catch(winrt::hresult_error const& error){failure=error.message();}
            catch(std::exception const& error){failure=winrt::to_hstring(error.what());}
            catch(...){failure=winrt::hresult_error(winrt::to_hresult()).message();}
            co_await ui;Busy=false;if(!Closed){if(!failure.empty()){Invalidate();Catalog=Json::object();Result.Text(std::wstring(failure.c_str())+Text(L"\nRefresh and review before proceeding.",L"\n请刷新并重新审查后再继续。"));}Form();}
        }
    };
    auto state=std::make_shared<State>();state->Execute=std::move(execute);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
    // Bind requests to the effective caller; this reads identity only.
    winrt::handle token;if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
    {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
    DWORD size=0;::GetTokenInformation(token.get(),TokenUser,nullptr,0,&size);if(!size||size>65536)winrt::throw_last_error();
    std::vector<unsigned char> buffer(size);winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,buffer.data(),size,&size));
    PWSTR sid=nullptr;winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid,&sid));
    try{state->Owner=winrt::to_string(sid);}catch(...){::LocalFree(sid);throw;}::LocalFree(sid);
    std::weak_ptr<State> weak=state;state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(state->Text(L"Host VM group file access",L"宿主虚拟机组文件访问")));
    state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,L"HcsVmGroupFileAccessManager");
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Files,L"HcsVmGroupFileAccessFile");
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Review,L"HcsVmGroupFileAccessScopeReview");
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Confirm,L"HcsVmGroupFileAccessExplicitConfirm");
    for(auto const& pair:{std::pair{L"HcsVmGroupFileAccessInspect",state->Text(L"Inspect selected file",L"检查所选文件")},
        std::pair{L"HcsVmGroupFileAccessCreateFile",state->Text(L"Create private managed copy",L"创建专用受管副本")},
        std::pair{L"HcsGrantVmGroupAccess",state->Text(L"Grant host VM group read access",L"授予宿主虚拟机组读取权限")},
        std::pair{L"HcsRevokeVmGroupAccess",state->Text(L"Revoke owned VM group grant",L"撤销已记录的虚拟机组授权")}})
    {Controls::ComboBoxItem item;item.Tag(winrt::box_value(pair.first));item.Content(winrt::box_value(pair.second));state->Action.Items().Append(item);}
    state->Action.SelectedIndex(0);state->Action.Header(winrt::box_value(state->Text(L"Operation",L"操作")));
    state->Files.Header(winrt::box_value(state->Text(L"Managed file (select explicitly)",L"受管文件（请明确选择）")));
    state->Source.Header(winrt::box_value(state->Text(L"Canonical absolute source file path",L"规范绝对源文件路径")));state->Source.MaxLength(2048);
    state->Confirm.Content(winrt::box_value(state->Text(L"I confirm this exact file, operation and host-wide read-only scope.",L"我确认此确切文件、操作及宿主范围的只读访问。")));
    state->Confirm.IsChecked(false);state->Refresh.Content(winrt::box_value(state->Text(L"Refresh files and journal",L"刷新文件与日志")));
    Controls::StackPanel content;content.Spacing(12);content.MinWidth(400);content.MaxWidth(760);Controls::TextBlock note;
    note.Text(state->Text(L"This group includes all VMs on the host. Only application-created managed copies are eligible. Refresh, choose an operation, review the exact file and scope, then confirm. Pending or uncertain records require manual investigation.",
        L"此组包含宿主上的所有虚拟机。仅应用创建的受管副本可操作。请刷新、选择操作、审查确切文件和范围后明确确认。待处理或不确定记录需人工检查。"));
    for(auto const& block:{note,state->Review,state->Result})block.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.IsTextSelectionEnabled(true);content.Children().Append(note);content.Children().Append(state->Refresh);content.Children().Append(state->Files);
    content.Children().Append(state->Action);content.Children().Append(state->Source);content.Children().Append(state->Review);content.Children().Append(state->Confirm);content.Children().Append(state->Result);
    Controls::ScrollViewer scroll;scroll.MaxHeight(660);scroll.Content(content);state->Dialog.Content(scroll);
    state->Action.SelectionChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Invalidate();});
    state->Files.SelectionChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Invalidate();});
    state->Source.TextChanged([weak](auto const&,auto const&){if(auto current=weak.lock())current->Invalidate();});
    state->Confirm.Checked([weak](auto const&,auto const&){if(auto current=weak.lock())current->Form();});
    state->Confirm.Unchecked([weak](auto const&,auto const&){if(auto current=weak.lock())current->Form();});
    state->Refresh.Click([weak](auto const&,auto const&)->winrt::fire_and_forget{if(auto current=weak.lock())co_await current->Run(true);});
    state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
    {args.Cancel(true);auto deferral=args.GetDeferral();if(auto current=weak.lock())co_await current->Run(false);deferral.Complete();});
    auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto current=weak.lock()){current->Closed=true;current->Dialog.Hide();}});
    state->Form();co_await state->Dialog.ShowAsync();state->Closed=true;
}
}
