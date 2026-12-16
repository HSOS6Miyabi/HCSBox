// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactRequest.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <memory>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncAction ShowCheckpointArtifactManager(winrt::Windows::UI::Xaml::FrameworkElement anchor,
        std::function<nlohmann::json(nlohmann::json const&)> execute)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!execute)co_return;
        struct State : std::enable_shared_from_this<State>
        {
            Controls::ContentDialog Dialog;Controls::TextBlock Summary,Details,Result,PreviewDetails;Controls::Button Refresh,Preview;
            Controls::StackPanel Rows;
            std::function<Json(Json const&)> Execute;Json Analysis=Json::object();
            std::vector<std::pair<std::string,Controls::CheckBox>> Candidates;
            std::vector<std::string> Selected()const
            {
                std::vector<std::string> result;
                for(auto const& [id,row]:Candidates)
                {
                    auto checked=row.IsChecked();
                    if(checked&&checked.Value())result.push_back(id);
                }
                return result;
            }
            bool Busy=false,Closed=false,Chinese=false;
            std::wstring Text(wchar_t const* english,wchar_t const* chinese)const{return Chinese?chinese:english;}
            void Buttons()
            {
                if(Closed)return;Refresh.IsEnabled(!Busy);Dialog.IsSecondaryButtonEnabled(!Busy);
                auto const complete=Analysis.value("CensusComplete",false);
                for(auto const& candidate:Candidates)candidate.second.IsEnabled(!Busy&&complete);
                auto const hasSelection=complete&&!Selected().empty();
                Dialog.IsPrimaryButtonEnabled(!Busy&&hasSelection);Preview.IsEnabled(!Busy&&hasSelection);
            }
            void Fill(Json analysis)
            {
                if(!analysis.is_object()||analysis.value("Version",0)!=1||!analysis.at("CensusComplete").is_boolean()||
                    !analysis.at("Candidates").is_array()||analysis.at("Candidates").size()>64||!analysis.at("IncompleteReasons").is_array()||
                    analysis.at("IncompleteReasons").size()>64)throw winrt::hresult_invalid_argument();
                auto const& revision=analysis.at("LedgerRevision");if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))throw winrt::hresult_invalid_argument();
                Candidates.clear();Rows.Children().Clear();PreviewDetails.Text(L"");std::set<std::string> unique;
                auto weak=weak_from_this();
                for(auto const& item:analysis.at("Candidates"))
                {
                    auto id=CanonicalNativeCheckpointId(item.at("Id").get<std::string>());if(!unique.emplace(id).second)throw winrt::hresult_invalid_argument();
                    auto kind=item.at("Kind").get<std::string>();std::wstring label;
                    if(kind=="VirtualDisk")label=Text(L"Virtual disk",L"虚拟磁盘");else if(kind=="GuestState")label=Text(L"Guest state",L"客体状态");
                    else if(kind=="RuntimeState")label=Text(L"Runtime state",L"运行时状态");else if(kind=="MemoryState")label=Text(L"Saved memory",L"保存的内存");else throw winrt::hresult_invalid_argument();
                    auto bytes=item.at("Bytes").get<std::uint64_t>();
                    Controls::CheckBox row;row.IsChecked(false);
                    Controls::TextBlock caption;caption.TextWrapping(Xaml::TextWrapping::Wrap);
                    caption.Text(label+L" · "+std::to_wstring(bytes/1024/1024)+L" MiB\n"+std::wstring(winrt::to_hstring(id).c_str()));
                    row.Content(caption);
                    auto changed=[weak](auto const&,auto const&)
                    {if(auto current=weak.lock()){current->PreviewDetails.Text(L"");current->Buttons();}};
                    row.Checked(changed);row.Unchecked(changed);
                    Candidates.emplace_back(std::move(id),row);Rows.Children().Append(row);
                }
                auto count=analysis.at("ReclaimableCount").get<std::uint64_t>(),bytes=analysis.at("EstimatedBytes").get<std::uint64_t>();
                Summary.Text(analysis.at("CensusComplete").get<bool>()?
                    Text(L"Proven unreferenced files: ",L"已证明无引用的文件：")+std::to_wstring(count)+Text(L". Estimated total: ",L"。预计总计：")+std::to_wstring(bytes/1024/1024)+L" MiB.":
                    Text(L"Storage references could not be fully verified. No new deletion is authorized. Close older runtimes and inspect retained journals or external consumers, then refresh.",
                        L"无法完整验证存储引用，当前不允许新的删除。请关闭旧版运行时并检查保留的日志或外部使用者，然后刷新。"));
                Details.Text(Text(L"Select the files to reclaim (up to 64 shown). No files are selected by default.",
                    L"请选择要回收的文件（最多显示 64 个）。默认不选中任何文件。"));
                Analysis=std::move(analysis);Buttons();
            }
            winrt::Windows::Foundation::IAsyncAction Run(std::string action)
            {
                if(Busy||Closed)co_return;Busy=true;Buttons();auto ui=winrt::apartment_context();winrt::hstring failure;
                try
                {
                    Json request={{"Version",1},{"Action",action}};
                    if(action=="ReclaimArtifacts"||action=="PreviewArtifactSelection")
                    {
                        request=BuildReviewedCheckpointArtifactReclaimRequest(Analysis,Selected());
                        request["Action"]=action;
                    }
                    (void)ParseCheckpointArtifactRequest(request);co_await winrt::resume_background();auto result=Execute(request);
                    if(!result.is_object()||!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"Checkpoint storage operation failed.");
                    if(action=="PreviewArtifactSelection")
                    {
                        co_await ui;
                        if(!Closed)
                        {
                            if(result.at("ReadOnly")!=true||result.at("LedgerRevision")!=request.at("ExpectedLedgerRevision")||
                                !result.at("ProposedOrder").is_array()||!result.at("Retained").is_array()||
                                result.at("ProposedOrder").size()+result.at("Retained").size()!=request.at("ArtifactIds").size())
                                throw winrt::hresult_error(E_FAIL,L"Checkpoint selection preview did not match the request.");
                            std::set<std::string> remaining;
                            for(auto const& id:request.at("ArtifactIds"))remaining.emplace(id.get<std::string>());
                            auto label=[&](Json const& value)
                            {
                                auto id=CanonicalNativeCheckpointId(value.get<std::string>());
                                if(!remaining.erase(id))throw winrt::hresult_error(E_FAIL,L"Unexpected ID in checkpoint selection preview.");
                                return std::wstring(winrt::to_hstring(id).c_str());
                            };
                            auto text=Text(L"Preview only. Reclaim checks dependencies again before touching files.\nProposed order (children first):",
                                L"仅预览。实际回收前将再次检查依赖关系。\n建议顺序（子盘优先）：");
                            if(result.at("ProposedOrder").empty())text+=Text(L" none",L" 无");
                            for(auto const& item:result.at("ProposedOrder"))text+=L"\n"+label(item);
                            for(auto const& item:result.at("Retained"))
                                text+=Text(L"\nRetained: ",L"\n保留：")+label(item.at("Id"))+
                                    (item.at("Reason")=="RetainedArtifactDependency"?
                                        Text(L" (another retained file depends on it)",L"（另一个保留文件依赖它）"):
                                        Text(L" (not eligible under the current census)",L"（当前清查中不符合回收条件）"));
                            PreviewDetails.Text(text);
                        }
                        Busy=false;Buttons();co_return;
                    }
                    auto analysis=action=="AnalyzeArtifacts"?result:Execute({{"Version",1},{"Action","AnalyzeArtifacts"}});
                    co_await ui;if(!Closed)
                    {
                        Fill(std::move(analysis));
                        if(action!="AnalyzeArtifacts")
                        {
                            std::size_t deleted=0,pending=0,notStarted=0;
                            for(auto const& item:result.at("Results"))
                            {
                                auto outcome=item.at("Outcome").get<std::string>();
                                if(outcome=="Deleted"||outcome=="RecoveredAbsent")++deleted;
                                else if(outcome=="NotAttemptedDeadline")++notStarted;
                                else if(outcome!="AlreadyDeleted")++pending;
                            }
                            auto outside=result.value("PendingOutsideBatch",std::size_t{});
                            std::size_t released=0,journalHeld=0;
                            if(result.contains("ReferenceRecovery"))for(auto const& item:result.at("ReferenceRecovery").at("Results"))
                            {
                                if(item.at("Outcome")=="StoppedOwnerReferenceReleased")++released;
                                else if(item.at("Outcome")=="CheckpointJournalRetained")++journalHeld;
                            }
                            Result.Text(Text(L"Files confirmed absent: ",L"已确认移除的文件：")+std::to_wstring(deleted)+Text(L". Retained or pending: ",L"。保留或待恢复：")+std::to_wstring(pending)+
                                Text(L". Stopped-owner references released: ",L"。已释放的停止所有者引用：")+std::to_wstring(released)+L"."+
                                (notStarted?Text(L" Not started before the deadline: ",L" 截止前未开始：")+std::to_wstring(notStarted)+L".":std::wstring())+
                                (outside?Text(L" Pending deletion journals outside this batch: ",L" 此批次之外的待删除日志：")+std::to_wstring(outside)+L".":std::wstring())+
                                (journalHeld?
                                    Text(L" References retained by unresolved checkpoint journals: ",L"。未解决检查点日志保留的引用：")+std::to_wstring(journalHeld)+
                                    Text(L". Resolve the checkpoint operation first.",L"。请先解决未完成的检查点操作。"):std::wstring()));
                        }
                    }
                }
                catch(winrt::hresult_error const& error){failure=error.message();}
                catch(std::exception const& error){failure=winrt::to_hstring(error.what());}
                catch(...){failure=winrt::hresult_error(winrt::to_hresult()).message();}
                co_await ui;Busy=false;if(!Closed){if(!failure.empty()){Candidates.clear();Rows.Children().Clear();PreviewDetails.Text(L"");Result.Text(failure);}Buttons();}
            }
        };
        auto state=std::make_shared<State>();state->Execute=std::move(execute);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        std::weak_ptr<State> weak=state;state->Dialog.XamlRoot(anchor.XamlRoot());
        state->Dialog.Title(winrt::box_value(state->Text(L"Checkpoint storage reclamation",L"检查点存储回收")));
        state->Dialog.PrimaryButtonText(state->Text(L"Reclaim selected files",L"回收选中的文件"));
        state->Dialog.SecondaryButtonText(state->Text(L"Recover references and deletion",L"恢复引用和待完成删除"));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));
        state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);state->Refresh.Content(winrt::box_value(state->Text(L"Refresh analysis",L"刷新分析")));
        state->Preview.Content(winrt::box_value(state->Text(L"Preview selection",L"预览所选文件")));
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,L"CheckpointArtifactManager");
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Refresh,L"CheckpointArtifactRefresh");
        Controls::StackPanel content;content.Spacing(12);content.MinWidth(360);content.MaxWidth(660);Controls::TextBlock scope;
        scope.Text(state->Text(L"This manages acknowledged HCSBox checkpoint files across all managed VMs on this computer. Review and select files below before reclaiming. Active, saved-memory, external and uncertain dependencies remain retained. Recovery may complete a previously requested deletion after a new proof.",
            L"这里管理本机所有托管虚拟机中经确认由 HCSBox 创建的检查点文件。请在下方审查并选择要回收的文件。活动、保存内存、外部或不确定的依赖将保留。恢复操作在重新验证后可能完成先前请求的删除。"));scope.TextWrapping(Xaml::TextWrapping::Wrap);
        for(auto const& text:{scope,state->Summary,state->Details,state->Result,state->PreviewDetails})text.TextWrapping(Xaml::TextWrapping::Wrap);
        content.Children().Append(scope);content.Children().Append(state->Summary);content.Children().Append(state->Details);content.Children().Append(state->Rows);content.Children().Append(state->Preview);content.Children().Append(state->PreviewDetails);
        content.Children().Append(state->Refresh);content.Children().Append(state->Result);
        Controls::ScrollViewer scroll;scroll.MaxHeight(580);scroll.Content(content);state->Dialog.Content(scroll);
        state->Refresh.Click([weak](auto const&,auto const&)->winrt::fire_and_forget{if(auto current=weak.lock())co_await current->Run("AnalyzeArtifacts");});
        state->Preview.Click([weak](auto const&,auto const&)->winrt::fire_and_forget
        {if(auto current=weak.lock())co_await current->Run("PreviewArtifactSelection");});
        state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {args.Cancel(true);auto deferral=args.GetDeferral();if(auto current=weak.lock())co_await current->Run("ReclaimArtifacts");deferral.Complete();});
        state->Dialog.SecondaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {args.Cancel(true);auto deferral=args.GetDeferral();if(auto current=weak.lock())co_await current->Run("RecoverArtifactDeletion");deferral.Complete();});
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto current=weak.lock()){current->Closed=true;current->Dialog.Hide();}});
        co_await state->Run("AnalyzeArtifacts");if(!state->Closed&&anchor.IsLoaded())co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
