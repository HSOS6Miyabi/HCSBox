// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointTree.h"
#include "CheckpointTreePresentation.h"
#include "CheckpointConfirmation.h"
#include "CheckpointVisualSequence.h"
#include "CheckpointManagerReadback.h"
#include "CheckpointManagerTreeCandidate.h"
#include "NativeCheckpointRequest.h"
#include "NativeCheckpointRecoveryView.h"
#include "NativeCheckpointStateCapability.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <functional>
#include <memory>
#include <exception>
#include <optional>
#include <Mile.Helpers.h>

namespace NanaBox
{
    // Callbacks carry a fixed, authenticated worker/configuration binding.
    // They must not borrow a connection-window pointer across background work.
    struct NativeCheckpointViewOperations
    {
        std::function<nlohmann::json()> Read;
        std::function<nlohmann::json(nlohmann::json const&)> Execute;
        std::function<void(std::wstring const&,winrt::hstring const&)> VisualReport; // App-owned mock only.
    };
    inline winrt::Windows::Foundation::IAsyncAction ShowNativeCheckpointManager(
        winrt::Windows::UI::Xaml::FrameworkElement Anchor,NativeCheckpointViewOperations Operations,
        bool Standalone=false,std::function<void()> CloseStandalone={})
    {
        namespace Xaml=winrt::Windows::UI::Xaml;
        namespace Controls=Xaml::Controls;
        using Json=nlohmann::json;
        if(!Anchor||!Anchor.IsLoaded()||!Anchor.XamlRoot()||!Operations.Read||!Operations.Execute)co_return;
        bool Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        struct State
        {
            Controls::ContentDialog Dialog;
            Controls::TreeView Tree;
            Controls::ComboBox Action,Mode;
            Controls::TextBox Name,NewName,RecoveryDetails;
            Controls::CheckBox Fallback;
            Controls::TextBlock Description,Result;
            Controls::StackPanel Fields;
            Controls::Border EmptyCard;
            Controls::Button RunButton,CloseButton;
            Xaml::FrameworkElement Root{nullptr};
            Controls::Flyout Confirmation{nullptr};
            std::function<void()> CloseWindow;
            bool Standalone=false;
            Json Catalog=Json::object();
            NativeCheckpointViewOperations Operations;
            bool Closed=false,Busy=false,Chinese=false;
            winrt::handle WorkFinished{::CreateEventW(nullptr,TRUE,TRUE,nullptr)};
            winrt::handle WindowClosed{::CreateEventW(nullptr,TRUE,FALSE,nullptr)};
            std::string Selected,CurrentLeaf;
            std::uint64_t Revision=0;
            CheckpointManagerReadback Readback;
            std::wstring Text(wchar_t const* English,wchar_t const* Local)const{return Chinese?Local:English;}
            std::string ActionName()const
            {return winrt::to_string(winrt::unbox_value<winrt::hstring>(Action.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
            Json Recovery()const
            {
                if(!Readback.Fresh()||!Catalog.contains("PendingOperation")||Catalog.at("PendingOperation").is_null())return nullptr;
                auto const& pending=Catalog.at("PendingOperation");
                if(pending.contains("Recovery"))return pending.at("Recovery");
                if(IsNativeStoppedDeletionJournal(pending))return DescribeNativeStoppedDeletionReadback(Catalog,pending);
                if(pending.contains("Payload")&&pending.at("Payload").is_object()&&(pending.at("Payload").value("OnlineCapture",false)||pending.at("Payload").value("ContinuationCapture",false)))
                    return BuildNativeCheckpointPendingRecovery(pending);
                return nullptr;
            }
            void ShowRecovery()
            {
                auto recovery=Recovery();RecoveryDetails.Visibility(recovery.is_null()?Xaml::Visibility::Collapsed:Xaml::Visibility::Visible);
                if(recovery.is_null()){RecoveryDetails.Text(L"");return;}
                auto const& pending=Catalog.at("PendingOperation");
                std::wstring report=Text(L"Pending operation: ",L"未完成操作：")+std::wstring(winrt::to_hstring(pending.at("Id").get<std::string>()).c_str());
                report+=Text(L"\nLast journal phase: ",L"\n日志最后阶段：")+
                    std::wstring(winrt::to_hstring(recovery.value("LastPhase",pending.value("Phase",std::string()))).c_str());
                if(recovery.value("StoppedDeletionReadback",false))
                {
                    auto status=recovery.value("Status",std::string());
                    if(status=="LegacyDeletionRetained")
                        report+=Text(L"\nThis older deletion has no exact merge-completion record. Keep all disk files and the journal. Recovery will not retry the merge.",
                            L"此旧删除操作没有可精确核验的合并完成记录。请保留所有磁盘文件和日志。恢复不会重试合并。");
                    else if(status=="ExactDeletionPublication")
                        report+=Text(L"\nProtected catalog and configuration match the published removal. Recover can verify target identities and finish the journal after the VM exits; this view did not verify disk contents.",
                            L"受保护目录和配置与已发布的删除一致。虚拟机退出后，可通过恢复核对目标身份并结束日志；此处未验证磁盘内容。");
                    else if(status=="DeletionConfigurationOnly")
                        report+=Text(L"\nThe new configuration is present, but the catalog is still at the original revision. Publication is incomplete. Stopped recovery must verify the retained files before completing it.",
                            L"新配置已写入，但目录仍处于原修订版。发布未完成。离线恢复必须先核验保留的文件。");
                    else if(status=="DeletionPublicationIncomplete")
                        report+=Text(L"\nThe original configuration and catalog revision are still present. Removal publication is incomplete; prepared copies may remain. Stopped recovery revalidates its journal and files.",
                            L"配置和目录仍处于原版本。删除发布未完成，可能仍有预备副本。离线恢复会重新核验日志和文件。");
                    else if(status=="DeletionMetadataConflict")
                        report+=Text(L"\nThe protected metadata does not agree. Preserve the journal and every file; do not infer that removal finished.",
                            L"受保护元数据不匹配。请保留日志和所有文件，不要推断删除已完成。");
                    else report+=Text(L"\nThis peer did not report removal publication evidence.",L"此对端未报告删除发布证据。");
                    RecoveryDetails.Text(report);return;
                }
                if(recovery.value("StoppedJournalReconcileAvailable",false))
                {
                    report+=Text(L"\nGuest thaw and catalog publication were confirmed. Once the runtime has exited, select Reconcile production journal to finish metadata recovery.",
                        L"\n已确认客体解冻和目录发布。运行时退出后，选择“协调生产检查点日志”完成元数据恢复。");
                    RecoveryDetails.Text(report);return;
                }
                if(recovery.value("PendingProductionSave",false))
                {
                    auto publication=recovery.value("CatalogPublicationEvidence",std::string());
                    if(recovery.value("LiveGuestThawWitnessAvailable",false))
                        report+=Text(L"\nThe protected catalog's revision and operation ID match the continuation journal. If the original recovery process is unavailable, reconciliation only checks the receipt from the exact already-running continuation. It does not start, resume, or thaw the guest. If the guest or receipt is gone, the journal remains fenced.",
                            L"\n受保护目录的修订号和操作 ID 与续接日志一致。若原恢复进程不可用，协调只检查已在运行的同一续接实例所提供的回执，不会启动、恢复或解冻客体。若实例或回执已不存在，日志继续保持隔离。");
                    else if(recovery.value("Status",std::string())=="ContinuationCatalogNotVerified")
                        report+=Text(L"\nThe journal records continuation evidence, but the matching catalog publication could not be confirmed. Preserve the journal and all files; inspect the original recovery context before doing anything else.",
                            L"\n日志包含续接证据，但无法确认对应的目录发布。保留日志及全部文件，先检查原恢复上下文再采取其他操作。");
                    else
                        report+=Text(L"\nInspect the original production save. Use reconciliation only with the exact original recovery context. Pending or unknown native results remain fenced; do not start or resume the guest manually.",
                            L"\n请检查原生产保存。协调必须使用精确的原恢复上下文。原生结果仍待完成或未知时保持隔离；请勿手动启动或恢复客体。");
                    if(publication=="MatchingPublication"&&!recovery.value("LiveGuestThawWitnessAvailable",false))
                        report+=Text(L"\nThe catalog publication marker matches; the guest thaw receipt is not confirmed.",L"\n目录发布标记匹配，但尚未确认客体解冻回执。");
                    RecoveryDetails.Text(report);return;
                }
                report+=L"\nCutConfirmed: "+Text(recovery.value("CutConfirmed",false)?L"recorded":L"not recorded",recovery.value("CutConfirmed",false)?L"已记录":L"未记录");
                auto state=recovery.value("Status",std::string());
                report+=L"\n"+Text(L"Recovery status: ",L"恢复状态：")+std::wstring(winrt::to_hstring(state).c_str());
                bool stoppedRecoveryGuidance=CheckpointRecoveryReportedFlag(recovery,"CanAttemptStoppedRecovery");
                if (CheckpointRecoveryReportedFlag(recovery,"OnlineThawFence"))
                {
                    using Advice=CheckpointOnlineThawAdvice;
                    auto const advice=DescribeCheckpointOnlineThawAdvice(recovery);
                    stoppedRecoveryGuidance=advice==Advice::StoppedValidatePublication||
                        advice==Advice::StoppedValidateCut||advice==Advice::StoppedValidateRecordedReceipt;
                    auto const evidence=OnlineThawCatalogEvidenceText(recovery);
                    if(evidence=="PublishedEntry")
                    {
                        report+=Text(L"\nThe protected catalog contains the exact checkpoint record. This does not verify current HCS disk attachments.",
                            L"\n受保护目录中有与日志完全一致的检查点记录。这不证明 HCS 当前挂载了哪些磁盘。");
                        report+=CheckpointRecoveryReportedFlag(recovery,"GuestThawReceiptRecorded")?
                            Text(L"\nA guest thaw receipt is recorded; journal cleanup remains pending.",L"\n已记录客体解冻回执，日志仍待收尾。"):
                            Text(L"\nGuest thaw is not yet confirmed by the journal.",L"\n日志尚未确认客体解冻。");
                    }
                    switch(advice)
                    {
                    case Advice::RefreshCatalog:
                        report+=Text(L"\nThe listing does not report whether the checkpoint was published or whether its original owner can finish recovery. Refresh the protected listing before deciding what to do. Refresh does not make recovery safe; retain the journal and disks.",
                            L"\n此列表未报告检查点是否已发布，也未证明原运行实例能否完成恢复。请先刷新受保护列表，再决定下一步。刷新不代表可安全恢复；请保留日志和磁盘。");break;
                    case Advice::PreserveConflict:
                        report+=Text(L"\nThe protected catalog and the cut journal do not agree. Preserve the disk files and journal. Have an administrator review the conflict; do not infer publication or guest thaw.",
                            L"\n受保护目录与切点日志不一致。请保留磁盘文件和日志，由管理员检查冲突；不要推断已发布或客体已解冻。");break;
                    case Advice::StoppedValidatePublication:
                        report+=Text(L"\nThe cut is recorded but the catalog remains at its original revision. Live retry is not offered. If the runtime has exited, Recover can revalidate the exact journal, configuration and disks before any publication.",
                            L"\n切点已记录，但目录仍处于原修订版，不能在线重试。若运行实例已退出，可通过“恢复”重新核对准确的日志、配置和磁盘；通过后才可发布。");break;
                    case Advice::LiveFinishRecordedReceipt:
                        report+=Text(L"\nThe original live owner can finish the existing journal without sending another thaw command.",
                            L"\n原运行实例可收尾原日志，无需再次发送解冻命令。");break;
                    case Advice::LiveRetryThaw:
                        report+=Text(L"\nRetry guest thaw can reconcile through the exact original running owner without repeating disk pivots.",
                            L"\n“重试客体解冻”可通过原运行实例进行协调，不会重复切换磁盘。");break;
                    case Advice::StoppedValidateRecordedReceipt:
                    case Advice::StoppedValidateCut:
                        report+=Text(L"\nLive retry is not offered by this listing. If the runtime has exited, Recover can revalidate the retained journal, configuration and disks. Runtime exit alone does not verify recovery or guest thaw.",
                            L"\n此列表未提供在线重试。若运行实例已退出，可通过“恢复”重新核对保留的日志、配置和磁盘；仅退出并不能证明可恢复或客体已解冻。");break;
                    default:
                        report+=Text(L"\nThe readback does not support an applicable recovery route. Preserve the journal and all disk files; do not guess the cut or thaw state.",
                            L"\n此读回未确认适用的恢复路径。请保留日志及全部磁盘文件，不要猜测切点或解冻状态。");break;
                    }
                }
                else if(stoppedRecoveryGuidance)
                    report+=state=="ConfirmedCutAwaitingPublication"?
                        Text(L"\nEvery disk pivot and the guest freeze cut were recorded as confirmed. Shut down and release the VM, then select Recover. Recovery still validates the exact journal, configuration and file identities before publishing; this is not proof of the current HCS attachments.",
                            L"\n日志已确认全部磁盘切换及客体冻结切点。请关闭并释放虚拟机，再选择恢复。恢复仍会验证精确日志、配置及文件身份后才发布；此信息不证明 HCS 当前实际挂载了哪些盘。"):
                        Text(L"\nNo disk pivot was recorded. Shut down and release the VM, then select Recover to retire the preparation safely. No consistent checkpoint is promised.",
                            L"\n尚未记录磁盘切换。请关闭并释放虚拟机，再选择恢复以安全结束预备操作。此项不承诺已生成一致检查点。");
                else
                    report+=Text(L"\nAutomatic recovery is unavailable for this unknown, partial or incomplete cut. Keep the VM stopped, preserve every parent/child disk and the protected journal, and have an administrator review authoritative attachment evidence. Do not guess an active disk, edit the journal or delete files. Automatic attachment reconciliation is not implemented; repeatedly selecting Recover cannot resolve this state.",
                        L"\n此切点结果未知、部分完成或证据不全，无法自动恢复。请保持虚拟机关闭，保留全部父盘、子盘和受保护日志，由管理员审查权威挂载证据。不要猜测活动盘、修改日志或删除文件。尚未实现自动挂载协调；反复选择恢复无法解决此状态。");
                if(stoppedRecoveryGuidance)
                    report+=Text(L"\nDo not resume a paused guest to retry. Stopped recovery requires the runtime to have exited; powering off loses unsaved RAM. Preserve all disk files and the journal.",
                        L"\n请勿恢复暂停的客体后重试。离线恢复要求运行实例已退出；强制关机会丢失未保存的内存内容。请保留全部磁盘文件和日志。");
                report+=Text(L"\nReason: ",L"\n原因：")+std::wstring(winrt::to_hstring(recovery.value("Reason",std::string())).c_str());
                report+=Text(L"\nDisk identities below come from the journal, not a query of current HCS attachments. Prepared = not yet attempted; Attempted = result unknown; Confirmed = HCS request completed. A complete production cut additionally requires CutConfirmed and all publication data.\n",
                    L"\n以下磁盘身份来自日志，并非对 HCS 当前挂载的查询。Prepared 表示尚未尝试；Attempted 表示结果未知；Confirmed 表示 HCS 请求已完成。完整生产切点还必须具有 CutConfirmed 及全部发布数据。\n");
                for(auto const& row:recovery.at("Disks"))
                {
                    auto index=row.at(0).get<std::size_t>();auto const& controllers=recovery.at("Controllers");
                    auto controller=index<controllers.size()?controllers.at(index).get<std::string>():std::string("?");
                    report+=L"\n"+Text(L"Controller ",L"控制器 ")+std::wstring(winrt::to_hstring(controller).c_str())+L", LUN "+std::to_wstring(row.at(1).get<std::uint32_t>())+
                        L": "+std::wstring(winrt::to_hstring(row.at(2).get<std::string>()).c_str());
                    auto identity=[&](std::size_t column){auto value=row.at(column).get<std::string>();return value.empty()?Text(L"not recorded",L"尚未记录"):std::wstring(winrt::to_hstring(value).c_str());};
                    report+=L"\n  "+Text(L"Parent backing identity: ",L"父盘文件身份：")+identity(3);
                    report+=L"\n  "+Text(L"Child backing identity: ",L"子盘文件身份：")+identity(4)+L"\n";
                }
                if(!recovery.value("DiskDiagnosticsComplete",true))report+=Text(L"\nDisk diagnostics are incomplete: the journal exceeds the supported topology. Preserve the original journal for review.",L"\n磁盘诊断不完整：日志超出了支持的拓扑。请保留原始日志供审查。");
                RecoveryDetails.Text(report);
            }
            void SelectNode(Controls::TreeViewNode const& Node)
            {
                Selected=Node?winrt::to_string(winrt::unbox_value<winrt::hstring>(Node.Content().as<Controls::StackPanel>().Tag())):std::string();
                if (ActionName() == "Rename") NewName.Text(L"");
                Form();
            }
            void Form()
            {
                auto action=ActionName();bool create=action=="Create",preflight=action=="RestorePreflight",inspect=preflight||action=="ProcessorRequirements"||action=="MemoryProcessorRequirements";
                bool rename = action == "Rename";
                Name.Visibility(create ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
                NewName.Visibility(rename ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
                auto captureFields = create ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed;
                Mode.Visibility(captureFields);Fallback.Visibility(captureFields);
                bool selected=action=="DeleteCurrentLeaf"?!CurrentLeaf.empty():!Selected.empty();bool pending=Catalog.contains("PendingOperation")&&!Catalog.at("PendingOperation").is_null();
                bool enabled=!Catalog.contains("Policy")||ParseCheckpointPolicy(Catalog.at("Policy")).Enabled;
                // Missing fields from older peers are unknown, never an
                // implicit promise of support or a reason to disable all modes.
                auto capability=[this](char const* Key)->std::optional<bool>
                {if(!Readback.Fresh()||!Catalog.contains(Key)||!Catalog.at(Key).is_boolean())return {};return Catalog.at(Key).get<bool>();};
                auto running=capability("RuntimeRunning"),standard=capability("OnlineStandardStateSupported"),production=capability("OnlineProductionStateSupported");
                bool onlineRunning=running&&*running;
                bool standardUnavailable=onlineRunning&&standard&&!*standard;
                bool productionUnavailable=onlineRunning&&production&&!*production;
                bool standardMode=Mode.SelectedItem()&&winrt::unbox_value<winrt::hstring>(Mode.SelectedItem().as<Controls::ComboBoxItem>().Tag())==L"Standard";
                if(standardUnavailable&&Fallback.IsChecked()&&Fallback.IsChecked().Value())Fallback.IsChecked(false);
                Fallback.IsEnabled(!Busy&&!standardMode&&!standardUnavailable);
                for(auto const& Item:Mode.Items())
                    if(winrt::unbox_value<winrt::hstring>(Item.as<Controls::ComboBoxItem>().Tag())==L"Standard")
                        Item.as<Controls::ComboBoxItem>().IsEnabled(!standardUnavailable);
                bool allowFallback=Fallback.IsChecked()&&Fallback.IsChecked().Value();
                auto recovery=Recovery();bool recoverable=recovery.is_null()||recovery.value("CanAttemptStoppedRecovery",false);
                bool pendingSave=action=="InspectPendingProductionSave"||action=="ReconcilePendingProductionSave";
                bool retryOnlineThaw = action == "RetryOnlineThaw";
                bool onlineFence = !recovery.is_null() && recovery.value("OnlineThawFence", false);
                bool hasPendingSave=!recovery.is_null()&&recovery.value("PendingProductionSave",false)&&!recovery.value("SourceRuntimeEpoch",std::string()).empty();
                Dialog.IsPrimaryButtonEnabled(pendingSave?!Busy&&hasPendingSave:(action!="Recover"||recoverable)&&!Busy&&(inspect?selected:action=="Refresh"||action=="Recover"?action=="Refresh"||pending:!pending&&((create&&enabled)||(!create&&selected))));
                if(create&&(standardMode?standardUnavailable:productionUnavailable&&(!allowFallback||standardUnavailable)))
                    Dialog.IsPrimaryButtonEnabled(false);
                if (rename && !IsNativeCheckpointRenameLabel(winrt::to_string(NewName.Text())))
                    Dialog.IsPrimaryButtonEnabled(false);
                if(hasPendingSave&&!pendingSave&&!preflight&&action!="Refresh")Dialog.IsPrimaryButtonEnabled(false);
                if (retryOnlineThaw)
                    Dialog.IsPrimaryButtonEnabled(!Busy && onlineFence && recovery.value("CanRetryOnlineThaw", false) &&
                        !recovery.value("SourceRuntimeEpoch", std::string()).empty());
                if ((onlineFence||(!recovery.is_null()&&recovery.value("StoppedDeletionReadback",false))) &&
                    onlineRunning && action=="Recover") Dialog.IsPrimaryButtonEnabled(false);
                Dialog.IsPrimaryButtonEnabled(Readback.Allows(action=="Refresh",Busy,Dialog.IsPrimaryButtonEnabled()));
                RunButton.IsEnabled(Dialog.IsPrimaryButtonEnabled());
                auto label=retryOnlineThaw?Text(L"Retry guest thaw",L"重试客体解冻"):action=="InspectPendingProductionSave"?Text(L"Inspect pending production save",L"检查待完成生产保存"):
                    action=="ReconcilePendingProductionSave"?
                        ((!recovery.is_null()&&recovery.value("StoppedJournalReconcileAvailable",false))?Text(L"Reconcile production journal",L"协调生产检查点日志"):
                            Text(L"Reconcile pending production save",L"协调待完成生产保存")):preflight?Text(L"Inspect restore preflight",L"检查还原前置条件"):inspect?Text(L"Read saved CPU requirements",L"读取保存的 CPU 要求"):action=="Create"?Text(L"Create checkpoint",L"创建检查点"):action=="Restore"?Text(L"Restore selected",L"还原所选检查点"):
                    rename?Text(L"Rename selected checkpoint",L"重命名所选检查点"):
                    action=="Delete"?Text(L"Delete selected checkpoint",L"删除所选检查点"):action=="DeleteSubtree"?Text(L"Delete selected subtree",L"删除所选子树"):
                    action=="DeleteCurrentLeaf"?Text(L"Delete current leaf and consolidate",L"删除当前叶并整理"):action=="Recover"?Text(L"Recover operation",L"恢复未完成操作"):Text(L"Refresh",L"刷新");
                RunButton.Content(winrt::box_value(label));ShowRecovery();
                Description.Text(retryOnlineThaw?
                    Text(L"Retry with the original live owner. This confirms guest thaw and finishes only the existing journal; it does not start or resume a VM or change a disk attachment.",
                        L"使用原运行实例重试，确认客体解冻后仅完成原日志；此操作不会启动或恢复虚拟机，也不会改变磁盘挂载。"):
                    pendingSave&&!recovery.is_null()&&recovery.value("StoppedJournalReconcileAvailable",false)?
                    Text(L"Finish the recorded production journal after the runtime exits. This action does not start the VM.",
                        L"运行时退出后完成已记录的生产检查点日志。此操作不会启动虚拟机。"):
                    pendingSave&&!recovery.is_null()&&recovery.value("LiveGuestThawWitnessAvailable",false)?
                    Text(L"With no original recovery process, reconciliation only looks for a receipt from the matching running continuation. It does not issue a new start, resume, or thaw command.",
                        L"若没有原恢复进程，协调仅查找运行中的匹配续接实例的回执，不会重新发送启动、恢复或解冻命令。"):
                    pendingSave?Text(L"Inspect the exact original recovery context before reconciling. Pending or unknown native results remain fenced. Preserve all journal and disk files.",L"协调前先检查精确的原恢复上下文。原生结果仍待完成或未知时保持隔离。保留全部日志和磁盘文件。"):preflight?Text(L"Compare the selected checkpoint with the saved destination configuration. No restore, file verification, or host compatibility check is performed.",L"比较所选检查点与已保存的目标配置。不会还原、验证文件或检查宿主兼容性。"):inspect?Text(L"Read CPU requirements from the selected immutable saved-state file. This does not test the current host, restore memory, start or migrate the VM.",L"读取所选不可变保存状态文件中的 CPU 要求。此项不测试当前宿主，也不会还原内存、启动或迁移虚拟机。"):
                    rename?Text(L"Change the selected checkpoint's display name. Its disk files, branches and VM state are unchanged.",L"只修改所选检查点的显示名称，不改动磁盘文件、分支或虚拟机状态。"):
                    action=="Restore"?Text(L"Shut down the VM first. Restoring replaces its current disk and saved execution state. The VM remains stopped until you start it.",L"请先关闭虚拟机。还原会替换其当前磁盘和保存的执行状态，之后虚拟机保持关闭，直到你主动启动。"):
                    action=="Delete"?Text(L"Shut down the VM first. Remove only the selected restore point and preserve its descendants. Current contents are preserved. Cold disks are copied into independent files; RAM checkpoints retain their exact original bindings. Extra space is required, and original files are retained.",L"请先关闭虚拟机。仅删除所选还原点，其后代和当前内容均保留。冷磁盘复制到独立文件，含内存的检查点保留原有精确绑定。需要额外空间，原文件保留。"):
                    action=="DeleteSubtree"?Text(L"Shut down the VM first. Remove the selected restore point and ALL descendant restore points. The active VM's current contents remain intact even when its logical parent is removed. This requires extra copy space and does not immediately reclaim original files.",L"请先关闭虚拟机。删除所选还原点及其全部后代还原点。即使当前逻辑父节点被移除，虚拟机当前内容仍保留。操作需要额外复制空间，不会立即回收原文件。"):
                    action=="DeleteCurrentLeaf"?Text(L"Shut down the VM first. This acts on the current leaf restore point, regardless of the tree selection, and is available only when the current restore point has no descendants. It is removed after current contents are copied into new standalone disks. Original disks and other branches are retained. Extra free space is required; this does not immediately reclaim the old files.",L"请先关闭虚拟机。此操作针对当前叶还原点，不受树中所选节点影响，仅在当前还原点没有后代时可用。当前内容复制到新的独立磁盘后，当前叶还原点才会移除。原磁盘和其他分支保留，需要额外可用空间，不会立即回收旧文件。"):
                    action=="Recover"?Text(L"Shut down the VM first. Continue or safely retire the exact protected operation journal. Disk files are retained when ownership is uncertain.",L"请先关闭虚拟机。继续或安全结束对应的受保护操作日志；无法确认所有权时保留磁盘文件。"):
                    action=="Create"?Text(L"For a running VM, Standard saves RAM when its configuration is eligible. Production capture of a running VM requires guest quiescing and excludes RAM. Standard fallback is available only when Standard state capture is eligible. Eligibility is checked again; guest checks and native HCS requests can still fail.",L"对于运行中的虚拟机，配置符合条件时标准检查点保存内存；生产捕获需要客体静默，且不包含内存。只有标准状态捕获符合条件时才能回退。执行时仍会重新验证；客体检查和原生 HCS 请求仍可能失败。"):
                    Text(L"Refresh the checkpoint tree and protected catalog revision.",L"刷新检查点树和受保护目录的修订版本。"));
                if(!Readback.Fresh())
                    Description.Text(Text(L"The displayed checkpoint list is not current. Select Refresh before any other operation.",
                        L"当前显示的检查点列表不是最新结果。请先选择“刷新”，再执行其他操作。"));
                else if(create)
                {
                    if(standardUnavailable&&productionUnavailable)
                        Description.Text(Description.Text()+Text(L"\nThe current running VM is not eligible for either Standard or Production capture. Shut down and release the VM first; offline checkpoint disk and configuration validation still applies.",L"\n当前运行中的虚拟机不符合标准或生产捕获条件。请先关闭并释放虚拟机；离线检查点仍须通过磁盘和配置验证。"));
                    else if(standardUnavailable)
                        Description.Text(Description.Text()+Text(L"\nStandard RAM capture and Standard fallback are unavailable for this running configuration. Production still requires successful guest quiescing and native validation; otherwise shut down first.",L"\n此运行配置无法使用标准内存捕获或标准回退。生产检查点仍须通过客体静默和原生验证；否则请先关闭虚拟机。"));
                    else if(productionUnavailable&&standard&&*standard)
                        Description.Text(Description.Text()+Text(L"\nThis runtime is not eligible for online Production capture. Select Standard, allow Standard fallback, or shut down first. Standard eligibility does not guarantee native acceptance.",L"\n此运行实例不符合在线生产捕获条件。可选择标准、允许标准回退，或先关闭虚拟机。符合标准捕获条件不代表原生请求一定会被接受。"));
                    else if(running&&!*running)
                        Description.Text(Description.Text()+Text(L"\nThe VM is stopped. Offline capture does not include RAM or require guest quiescing; disk and configuration validation still applies.",L"\n虚拟机已关闭。离线捕获不包含内存，也不需要客体静默；仍须通过磁盘和配置验证。"));
                    if(!running||(onlineRunning&&(!standard||!production)))
                        Description.Text(Description.Text()+Text(L"\nThe peer did not report complete current online eligibility. Missing capabilities are unknown; refresh or let native validation determine whether the requested capture is allowed.",L"\n对端未完整报告当前在线捕获条件。缺失能力视为未知；请刷新，或由执行时的原生验证判断所请求的捕获是否允许。"));
                }
                if(Readback.Fresh()&&action=="Restore")Description.Text(Description.Text()+Text(
                    L"\nOlder points without a state-capture witness show Unknown. Restore is refused when omitted firmware/runtime state cannot be proven safe; checkpoint files are retained.",
                    L"\n没有状态捕获凭据的旧检查点标记为未知。无法确认缺失固件／运行状态可安全还原时会拒绝操作，并保留检查点文件。"));
            }
            void Fill(Json value)
            {
                Readback.Invalidate();
                auto staged=StageCheckpointManagerTree(value);
                auto const& layout=staged.Layout;
                // Construct the replacement off-tree. Input validation and
                // per-row rendering failures must leave the old tree intact.
                std::map<std::string,Controls::TreeViewNode> nodes;
                for(auto const& [id,entry]:layout.Entries)
                {
                    Controls::TreeViewNode node;node.IsExpanded(true);Controls::StackPanel panel;panel.Spacing(2);panel.Tag(winrt::box_value(winrt::to_hstring(id)));
                    auto label=winrt::to_hstring(entry.Name);
                    if(id==layout.CurrentParentId)label=label+(Chinese?L" · 当前位置":L" · Current");
                    Controls::TextBlock name;name.Text(label);
                    Controls::TextBlock detail;detail.FontSize(12);detail.Opacity(0.7);detail.Text(winrt::to_hstring(entry.CreatedUtc)+L" · "+winrt::to_hstring(entry.Mode));
                    auto const state=staged.StateRecords.at(id);
                    if(state==NativeCheckpointStateRecord::Malformed)
                        detail.Text(detail.Text()+Text(L" · State capture record: Invalid",L" · 状态捕获记录：无效"));
                    else if(state==NativeCheckpointStateRecord::Unknown)
                        detail.Text(detail.Text()+Text(L" · State capture: Unknown",L" · 状态捕获：未知"));
                    panel.Children().Append(name);panel.Children().Append(detail);node.Content(panel);nodes.emplace(id,node);
                }
                for(auto const& [id,children]:layout.Children)for(auto const& child:children)nodes.at(id).Children().Append(nodes.at(child));
                std::vector<Controls::TreeViewNode> roots;
                roots.reserve(layout.Roots.size());
                for(auto const& root:layout.Roots)roots.push_back(nodes.at(root));

                if(Catalog.empty()&&staged.Policy)
                {
                    Mode.SelectedIndex(staged.Policy->Mode==CheckpointMode::Production?0:1);
                    Fallback.IsChecked(staged.Policy->FallbackToStandard);
                }
                auto displayedRoots=Tree.RootNodes();
                displayedRoots.Clear();
                for(auto const& root:roots)displayedRoots.Append(root);
                Catalog=std::move(value);Revision=staged.Revision;
                // Consolidation targets the validated catalog's current leaf,
                // never an unrelated selected restore point.
                CurrentLeaf=std::move(staged.CurrentLeaf);Selected.clear();NewName.Text(L"");
                const bool empty=layout.Roots.empty();
                Tree.Visibility(empty?Xaml::Visibility::Collapsed:Xaml::Visibility::Visible);
                EmptyCard.Visibility(empty?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);
                Readback.RecordFresh();
                Form();
            }
        };
        auto Current=std::make_shared<State>();Current->Chinese=Chinese;Current->Operations=std::move(Operations);
        Current->Standalone=Standalone;Current->CloseWindow=std::move(CloseStandalone);
        Current->Root=Anchor;
        winrt::check_pointer(Current->WorkFinished.get());
        winrt::check_pointer(Current->WindowClosed.get());
        auto Weak=std::weak_ptr<State>(Current);
        Current->Dialog.XamlRoot(Anchor.XamlRoot());Current->Dialog.Title(winrt::box_value(Chinese?L"原生检查点":L"Native checkpoints"));
        Current->Dialog.CloseButtonText(Chinese?L"关闭":L"Close");Current->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->Dialog,L"NativeCheckpointManager");
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->Action,L"NativeCheckpointAction");
        Controls::StackPanel Content;Content.Spacing(12);
        if(!Standalone){Content.MinWidth(360);Content.MaxWidth(680);}
        ConfigureCheckpointTreePresentation(Current->Tree);
        Current->Tree.SelectionMode(Controls::TreeViewSelectionMode::Single);Current->Tree.MinHeight(100);Current->Tree.MaxHeight(260);
        Current->Tree.Visibility(Xaml::Visibility::Collapsed);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->Tree,L"NativeCheckpointTree");
        Current->Tree.Loaded([Weak](auto const&,auto const&)
        {
            if(auto state=Weak.lock())
            {
                // The inbox UWP TreeView delegates its exposed automation peer
                // to the template's TreeViewList. Give that real control the
                // same stable attached ID; it does not inherit the root's ID.
                state->Tree.ApplyTemplate();
                std::vector<Xaml::DependencyObject> Parts{state->Tree};
                for(std::size_t Index=0;Index<Parts.size()&&Index<256;++Index)
                {
                    auto Part=Parts[Index];
                    if(auto List=Part.try_as<Controls::TreeViewList>())
                    {Xaml::Automation::AutomationProperties::SetAutomationId(List,L"NativeCheckpointTree");break;}
                    auto Count=Xaml::Media::VisualTreeHelper::GetChildrenCount(Part);
                    for(int Child=0;Child<Count&&Parts.size()<256;++Child)Parts.push_back(Xaml::Media::VisualTreeHelper::GetChild(Part,Child));
                }
            }
        });
        for(auto const& item:{std::pair{L"Create",Chinese?L"创建检查点":L"Create checkpoint"},
            {L"Restore",Chinese?L"还原检查点":L"Restore checkpoint"},
            {L"Delete",Chinese?L"删除所选检查点（保留后代）":L"Delete selected checkpoint (preserve descendants)"},
            {L"DeleteCurrentLeaf",Chinese?L"删除当前叶并整理":L"Delete current leaf and consolidate"},
            {L"DeleteSubtree",Chinese?L"删除所选检查点及全部后代":L"Delete selected checkpoint and all descendants"},
            {L"InspectPendingProductionSave",Chinese?L"检查待完成生产保存":L"Inspect pending production save"},
            {L"ReconcilePendingProductionSave",Chinese?L"协调待完成生产保存":L"Reconcile pending production save"},
            {L"Recover",Chinese?L"恢复未完成操作":L"Recover pending operation"},
            {L"RestorePreflight",Chinese?L"检查还原前置条件":L"Inspect restore preflight"},
            {L"ProcessorRequirements",Chinese?L"检查运行时 CPU 要求":L"Inspect runtime CPU requirements"},
            {L"MemoryProcessorRequirements",Chinese?L"检查保存内存的 CPU 要求":L"Inspect saved-memory CPU requirements"},{L"Refresh",Chinese?L"刷新":L"Refresh"},
            {L"Rename",Chinese?L"重命名检查点":L"Rename checkpoint"},
            {L"RetryOnlineThaw",Chinese?L"重试客体解冻":L"Retry guest thaw"}})
        {Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(item.first));choice.Content(winrt::box_value(item.second));Current->Action.Items().Append(choice);}
        Current->Action.Header(winrt::box_value(Chinese?L"操作":L"Operation"));Current->Action.SelectedIndex(0);
        Current->Name.Header(winrt::box_value(Chinese?L"检查点名称":L"Checkpoint name"));Current->Name.MaxLength(1024);
        Current->NewName.Header(winrt::box_value(Chinese?L"新名称":L"New checkpoint name"));Current->NewName.MaxLength(1024);
        for(auto const& item:{std::pair{L"Production",Chinese?L"生产":L"Production"},{L"Standard",Chinese?L"标准（含内存）":L"Standard (includes RAM)"}})
        {Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(item.first));choice.Content(winrt::box_value(item.second));Current->Mode.Items().Append(choice);}
        Current->Mode.Header(winrt::box_value(Chinese?L"检查点类型":L"Checkpoint type"));Current->Mode.SelectedIndex(0);
        Current->Fallback.Content(winrt::box_value(Chinese?L"生产能力不可用时允许回退到标准检查点":L"Allow Standard fallback when production is unavailable"));Current->Fallback.IsChecked(true);
        Current->Description.TextWrapping(Xaml::TextWrapping::Wrap);Current->Result.TextWrapping(Xaml::TextWrapping::Wrap);Current->Result.IsTextSelectionEnabled(true);
        Controls::StackPanel EmptyContent;EmptyContent.Spacing(8);
        Controls::TextBlock EmptyTitle;EmptyTitle.Text(Chinese?L"还没有检查点":L"No checkpoints yet");EmptyTitle.FontSize(18);
        Controls::TextBlock EmptyDescription;EmptyDescription.Text(Chinese?L"创建检查点后，还原点及其分支会显示在这里。":L"Restore points and their branches will appear here after you create a checkpoint.");EmptyDescription.TextWrapping(Xaml::TextWrapping::Wrap);
        EmptyContent.Children().Append(EmptyTitle);EmptyContent.Children().Append(EmptyDescription);
        Current->EmptyCard.Padding(Xaml::Thickness{20});Current->EmptyCard.CornerRadius(Xaml::CornerRadius{8});
        Current->EmptyCard.Background(Xaml::Media::SolidColorBrush(winrt::Windows::UI::Color{16,128,128,128}));
        Current->EmptyCard.Child(EmptyContent);Current->EmptyCard.Visibility(Xaml::Visibility::Collapsed);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->EmptyCard,L"NativeCheckpointEmptyState");
        Content.Children().Append(Current->Tree);Content.Children().Append(Current->EmptyCard);Content.Children().Append(Current->Action);Content.Children().Append(Current->Name);Content.Children().Append(Current->NewName);Content.Children().Append(Current->Mode);
        Current->RecoveryDetails.Header(winrt::box_value(Chinese?L"未完成检查点的恢复诊断":L"Pending checkpoint recovery diagnostics"));
        Current->RecoveryDetails.IsReadOnly(true);Current->RecoveryDetails.AcceptsReturn(true);Current->RecoveryDetails.TextWrapping(Xaml::TextWrapping::Wrap);
        Current->RecoveryDetails.MaxHeight(240);Current->RecoveryDetails.Visibility(Xaml::Visibility::Collapsed);
        Controls::ScrollViewer::SetVerticalScrollBarVisibility(Current->RecoveryDetails,Controls::ScrollBarVisibility::Auto);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->RecoveryDetails,L"NativeCheckpointRecoveryDiagnostics");
        Content.Children().Append(Current->Fallback);Content.Children().Append(Current->Description);Content.Children().Append(Current->RecoveryDetails);Content.Children().Append(Current->Result);
        Controls::ScrollViewer Scroll;if(!Standalone)Scroll.MaxHeight((std::max)(160.0,(std::min)(560.0,Anchor.XamlRoot().Size().Height-240.0)));Scroll.Content(Content);
        Xaml::Automation::AutomationProperties::SetAutomationId(Scroll,L"NativeCheckpointManagerContent");Scroll.HorizontalScrollBarVisibility(Controls::ScrollBarVisibility::Disabled);
        Scroll.VerticalScrollBarVisibility(Controls::ScrollBarVisibility::Auto);
        Xaml::FrameworkElement::SizeChanged_revoker resized;
        if(Standalone)
        {
            auto Host=Anchor.try_as<Controls::Panel>();
            if(!Host)throw winrt::hresult_invalid_argument(L"Standalone checkpoint manager requires a panel host.");
            // Keep the standalone header, scrolling form and footer in one inset column.
            // Explicit content alignment prevents ScrollViewer templates from centering the form.
            Content.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);
            Scroll.Padding(Xaml::Thickness{0});
            Scroll.HorizontalContentAlignment(Xaml::HorizontalAlignment::Stretch);
            Scroll.VerticalContentAlignment(Xaml::VerticalAlignment::Top);
            Controls::Grid Page;Page.Margin(Xaml::Thickness{24});Page.RowSpacing(20);
            Page.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);Page.VerticalAlignment(Xaml::VerticalAlignment::Stretch);
            Controls::RowDefinition HeaderRow,BodyRow,FooterRow;
            HeaderRow.Height({0,Xaml::GridUnitType::Auto});BodyRow.Height({1,Xaml::GridUnitType::Star});FooterRow.Height({0,Xaml::GridUnitType::Auto});
            Page.RowDefinitions().Append(HeaderRow);Page.RowDefinitions().Append(BodyRow);Page.RowDefinitions().Append(FooterRow);
            Controls::TextBlock Title;Title.Text(Chinese?L"检查点管理":L"Checkpoint manager");Title.FontSize(26);Title.TextWrapping(Xaml::TextWrapping::Wrap);
            Controls::Grid::SetRow(Scroll,1);Page.Children().Append(Title);Page.Children().Append(Scroll);
            Controls::StackPanel Footer;Footer.Orientation(Controls::Orientation::Horizontal);Footer.HorizontalAlignment(Xaml::HorizontalAlignment::Right);Footer.Spacing(12);
            Current->CloseButton.Content(winrt::box_value(Chinese?L"关闭":L"Close"));
            Current->RunButton.Content(winrt::box_value(Chinese?L"正在读取…":L"Loading…"));Current->RunButton.IsEnabled(false);
            Current->Result.Text(Chinese?L"正在读取检查点列表…":L"Loading checkpoint list…");
            Current->Action.IsEnabled(false);Current->Tree.IsEnabled(false);
            Footer.Children().Append(Current->RunButton);Footer.Children().Append(Current->CloseButton);Controls::Grid::SetRow(Footer,2);Page.Children().Append(Footer);
            Xaml::Automation::AutomationProperties::SetAutomationId(Page,L"NativeCheckpointManagerPage");
            Xaml::Automation::AutomationProperties::SetAutomationId(Current->RunButton,L"NativeCheckpointRun");
            Xaml::Automation::AutomationProperties::SetAutomationId(Current->CloseButton,L"NativeCheckpointClose");
            Host.Children().Clear();Host.Children().Append(Page);
            resized=Anchor.SizeChanged(winrt::auto_revoke,[Weak](auto const&,Xaml::SizeChangedEventArgs const& Args)
            {if(auto state=Weak.lock())state->Tree.MaxHeight((std::max)(100.0,Args.NewSize().Height*0.35));});
        }
        else
        {
            // Keep a real button inside the dialog so confirmation has a loaded
            // anchor and never opens a second ContentDialog on the same root.
            Content.Children().Append(Current->RunButton);
            Current->RunButton.HorizontalAlignment(Xaml::HorizontalAlignment::Right);
            Xaml::Automation::AutomationProperties::SetAutomationId(Current->RunButton,L"NativeCheckpointRun");
            Current->Dialog.Content(Scroll);
        }
        Current->Tree.ItemInvoked([Weak](auto const&,Controls::TreeViewItemInvokedEventArgs const& Args)
        {if(auto state=Weak.lock())if(auto Node=Args.InvokedItem().try_as<Controls::TreeViewNode>())state->SelectNode(Node);});
        Current->Action.SelectionChanged([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        Current->NewName.TextChanged([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        Current->Mode.SelectionChanged([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        Current->Fallback.Checked([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        Current->Fallback.Unchecked([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        auto Execute=[](std::shared_ptr<State> state)->winrt::Windows::Foundation::IAsyncAction
        {
            if(!state||state->Closed||state->Busy||!state->RunButton.IsEnabled())co_return;
            auto ui=winrt::apartment_context();state->Busy=true;::ResetEvent(state->WorkFinished.get());
            auto finished=Mile::ScopeExitTaskHandler([state](){::SetEvent(state->WorkFinished.get());});
            state->Form();state->Action.IsEnabled(false);state->Tree.IsEnabled(false);
            state->Name.IsEnabled(false);state->NewName.IsEnabled(false);state->Mode.IsEnabled(false);state->Fallback.IsEnabled(false);
            winrt::hresult failure{S_OK};
            winrt::hstring failureMessage;
            auto outcome=CheckpointManagerOutcome::NotSent;
            try
            {
                auto action=state->ActionName();Json request={{"Version",1},{"Action",action},{"ExpectedRevision",state->Revision}};
                if(action=="DeleteSubtree"){request["Action"]="Delete";request["IncludeDescendants"]=true;}
                if(action=="InspectPendingProductionSave"||action=="ReconcilePendingProductionSave"||action=="RetryOnlineThaw")
                    request["ExpectedRuntimeEpoch"]=state->Recovery().at("SourceRuntimeEpoch");
                if(action=="ProcessorRequirements"||action=="MemoryProcessorRequirements")
                {request["Action"]="ProcessorRequirements";request["SavedMemory"]=action=="MemoryProcessorRequirements";request["Id"]=state->Selected;}
                if(action=="Create")
                {
                    request["Name"]=winrt::to_string(state->Name.Text());CheckpointPolicy policy;
                    policy.Mode=ParseCheckpointMode(winrt::to_string(winrt::unbox_value<winrt::hstring>(state->Mode.SelectedItem().as<Controls::ComboBoxItem>().Tag())));
                    policy.FallbackToStandard=state->Fallback.IsChecked().Value();request["Policy"]=SerializeCheckpointPolicy(policy);
                }
                else if (action == "Rename")
                {
                    request["Id"] = state->Selected;
                    request["Name"] = winrt::to_string(state->NewName.Text());
                }
                else if(action=="DeleteCurrentLeaf")request["Id"]=state->CurrentLeaf;
                else if(action=="RestorePreflight"||action=="Restore"||action=="Delete"||action=="DeleteSubtree")request["Id"]=state->Selected;
                if(action!="Refresh")(void)ParseNativeCheckpointRequest(request);
                if(action!="Refresh"&&action!="RestorePreflight"&&action!="ProcessorRequirements"&&action!="MemoryProcessorRequirements"&&action!="InspectPendingProductionSave")
                {
                    state->Confirmation=Controls::Flyout();
                    bool destructive=action=="Restore"||action=="Delete"||action=="DeleteSubtree"||action=="DeleteCurrentLeaf"||action=="Recover";
                    auto approved=co_await ConfirmCheckpointAction(state->RunButton,
                        state->Description.Text(),winrt::unbox_value<winrt::hstring>(state->RunButton.Content()),
                        destructive,state->Confirmation);
                    state->Confirmation=nullptr;
                    if(state->Closed||!approved)
                    {
                        state->Busy=false;
                        if(!state->Closed)
                        {
                            state->Action.IsEnabled(true);state->Tree.IsEnabled(true);
                            state->Name.IsEnabled(true);state->NewName.IsEnabled(true);state->Mode.IsEnabled(true);state->Fallback.IsEnabled(true);state->Form();
                        }
                        co_return;
                    }
                }
                state->Readback.Invalidate();
                co_await winrt::resume_background();Json result=Json::object();
                if(action!="Refresh")
                {
                    outcome=CheckpointManagerOutcome::Unconfirmed;
                    result=state->Operations.Execute(request);
                    if(!result.is_object()||!result.contains("Success")||!result.at("Success").is_boolean())
                        throw winrt::hresult_error(E_UNEXPECTED,L"Checkpoint operation returned no valid acknowledgement.");
                    if(!result.at("Success").get<bool>())
                    {
                        outcome=CheckpointManagerOutcome::ReportedFailure;
                        throw winrt::hresult_error(E_FAIL,winrt::to_hstring(result.value("Error",std::string("Checkpoint operation failed"))));
                    }
                    outcome=CheckpointManagerOutcome::ReportedSuccess;
                }
                auto catalog=state->Operations.Read();co_await ui;
                if(!state->Closed)
                {
                    state->Fill(std::move(catalog));
                    state->Result.Text(result.value("StoppedJournalReconciled",false)?
                        state->Text(L"Production journal reconciled. The VM remains stopped.",L"已协调生产检查点日志，虚拟机仍处于停止状态。"):
                        (action=="InspectPendingProductionSave"&&result.value("LiveGuestThawWitnessState",std::string())=="ObservedNotRecorded")?
                        state->Text(L"The running guest returned a matching thaw receipt. Inspection did not record it or clear the recovery fence. Reconcile must verify the receipt again.",
                            L"运行中的客体返回了匹配的解冻回执。检查未记录回执，也未解除恢复隔离。协调时必须再次核验回执。"):
                        (action=="InspectPendingProductionSave"||(result.contains("RecoveryContextAvailable")&&!result.value("RecoveryContextAvailable",true)))?state->Text(L"Native save inspection (original execution remains fenced):\n",L"原生保存检查（原执行继续保持隔离）：\n")+std::wstring(winrt::to_hstring(result.dump(2)).c_str()):result.contains("FenceRequired")?state->Text(result.value("FenceRequired",true)?L"Original execution or guest thaw remains unconfirmed. Keep the process open and inspect again.":L"Original guest execution continued and thaw was confirmed. Recovery created no new checkpoint.",result.value("FenceRequired",true)?L"原执行或客体解冻仍未确认。请保持进程运行并再次检查。":L"原客体执行已继续并确认解冻，恢复未创建新检查点。"):
                        result.contains("RestorePreflight")?state->Text(
                            L"Restore preflight: configuration evidence only. No files or host compatibility were checked; an empty blocker list is not permission to restore.\n",
                            L"还原前置检查：仅显示配置证据。未验证文件或宿主兼容性；无已知阻碍不代表可以还原。\n")+
                            std::wstring(winrt::to_hstring(result.at("RestorePreflight").dump(2)).c_str()):
                        result.contains("Requirements")?state->Text(L"Saved processor requirements (this is not a host compatibility test):\n",L"保存的处理器要求（此项不是宿主兼容性测试）：\n")+std::wstring(winrt::to_hstring(result.at("Requirements").dump(2)).c_str()):
                        result.value("ArtifactMaintenancePending",false)?
                            (action=="RetryOnlineThaw"&&result.value("GuestThawConfirmed",false)?
                                state->Text(L"Guest thaw confirmed and the disk cut journal completed. Storage retirement remains pending verification; review checkpoint storage maintenance.",
                                    L"已确认客体解冻，切点日志已完成。存储退役仍待验证，请审查检查点存储维护。"):
                                state->Text(L"The checkpoint operation completed. Storage retirement remains pending verification; review checkpoint storage maintenance.",
                                    L"检查点操作已完成。存储退役仍待验证，请审查检查点存储维护。")):
                        result.value("FellBackToStandard",false)?state->Text(L"Created using Standard fallback; RAM was captured.",L"已回退为标准检查点，并保存了内存。"):
                        action=="RetryOnlineThaw"?state->Text(L"Guest thaw confirmed and the disk cut journal completed.",L"已确认客体解冻，切点日志已完成。"):
                        action=="Rename"?state->Text(L"Checkpoint renamed.",L"检查点已重命名。"):
                        action=="Refresh"?state->Text(state->Catalog.at("Checkpoints").empty()?L"No checkpoints yet.":L"Checkpoint list loaded.",state->Catalog.at("Checkpoints").empty()?L"还没有检查点。":L"检查点列表已加载。"):
                        state->Text(L"Operation completed.",L"操作已完成。"));
                }
            }
            catch(winrt::hresult_error const& error){failure=error.code();failureMessage=error.message();}
            catch(std::exception const& error){failure=winrt::to_hresult();failureMessage=winrt::to_hstring(error.what());}
            catch(...){failure=winrt::to_hresult();}
            // A failed capture can create a journal after the previous Read.
            // Refresh its diagnostics immediately instead of showing a stale
            // enabled Create/Recover button until the user manually refreshes.
            Json failedCatalog;
            if(FAILED(failure))
            {
                try{co_await winrt::resume_background();failedCatalog=state->Operations.Read();}catch(...){}
            }
            co_await ui;if(FAILED(failure)&&!state->Closed)
            {
                state->Readback.Invalidate();
                if(failedCatalog.is_object()&&failedCatalog.contains("Checkpoints"))
                {
                    try { state->Fill(std::move(failedCatalog)); }
                    catch (...) { state->Readback.Invalidate(); }
                }
                auto report=std::wstring((failureMessage.empty()?winrt::hresult_error(failure).message():failureMessage).c_str());
                if(outcome==CheckpointManagerOutcome::ReportedSuccess)
                    report=state->Text(
                        L"The operation returned success, but the follow-up failed. Do not submit it again based on this message.\n",
                        L"操作已返回成功，但后续步骤失败。请勿仅凭此消息重新提交。\n")+report;
                else if(outcome==CheckpointManagerOutcome::Unconfirmed)
                    report=state->Text(
                        L"The operation outcome could not be confirmed. Check the current catalog and journal before considering another request.\n",
                        L"无法确认操作结果。请先检查最新目录和日志，再考虑是否重新请求。\n")+report;
                if(!state->Readback.Fresh())
                    report+=state->Text(L"\nThe displayed list is stale. Use Refresh to check the protected catalog.",
                        L"\n显示的列表已过时。请使用“刷新”检查受保护目录。");
                state->Result.Text(winrt::hstring(report));
            }
            state->Busy=false;if(!state->Closed){state->Action.IsEnabled(true);state->Tree.IsEnabled(true);
                state->Name.IsEnabled(true);state->NewName.IsEnabled(true);state->Mode.IsEnabled(true);state->Fallback.IsEnabled(true);state->Form();}
        };
        Current->RunButton.Click([Weak,Execute](auto const&,auto const&)->winrt::fire_and_forget{co_await Execute(Weak.lock());});
        Current->CloseButton.Click([Weak](auto const&,auto const&)
        {
            if(auto state=Weak.lock())
            {
                if(state->Closed)return;
                state->Closed=true;if(state->Confirmation)state->Confirmation.Hide();::SetEvent(state->WindowClosed.get());
                if(state->CloseWindow)state->CloseWindow();
            }
        });
        // Only the explicit mock editor supplies VisualReport. The real Run
        // handler and this driver share Execute and SelectNode.
        Controls::ContentDialog::Opened_revoker VisualOpened;
        if(Current->Operations.VisualReport&&!Standalone)
        {
            auto Sequence=std::make_shared<CheckpointVisualSequence>();Sequence->Report=Current->Operations.VisualReport;
            // Coroutine parameters own their captures across acknowledgement
            // waits, even when dialog closure revokes the Opened subscription.
            auto Drive=[](std::weak_ptr<State> Weak,decltype(Execute) Execute,Controls::ScrollViewer Scroll,
                std::shared_ptr<CheckpointVisualSequence> Sequence)->winrt::fire_and_forget
            {
                auto state=Weak.lock();if(!state)co_return;
                auto Ui=winrt::apartment_context();
                std::string Step="open-manager";
                Controls::TreeViewNode VisualLeaf{nullptr};Controls::TreeViewItem LeafContainer{nullptr};
                std::vector<std::string> VisitedNodeIds;
                // Fixed mock-only continuation: recreate Refresh + scroll but
                // retain already-captured phases 01-03 from the previous package.
                wchar_t StartAt[32]{};auto StartLength=::GetEnvironmentVariableW(L"NANABOX_TEST_NATIVE_CHECKPOINT_SEQUENCE_START",StartAt,ARRAYSIZE(StartAt));
                bool AfterScroll=StartLength&&StartLength<ARRAYSIZE(StartAt)&&!::_wcsicmp(StartAt,L"after-scroll");
                auto Snapshot=[state,Scroll,&Step,&VisualLeaf,&LeafContainer,&VisitedNodeIds]()
                {return Json{{"Action",state->ActionName()},{"Selected",state->Selected},{"CurrentLeaf",state->CurrentLeaf},
                    {"SelectedNodeCount",state->Tree.SelectedNodes().Size()},{"Step",Step},
                    {"LeafFound",static_cast<bool>(VisualLeaf)},{"LeafContainerRealized",static_cast<bool>(LeafContainer)},
                    {"LeafContainerSelected",LeafContainer&&LeafContainer.IsSelected()},{"VisitedNodeIds",VisitedNodeIds},
                    {"Busy",state->Busy},{"RunEnabled",state->RunButton.IsEnabled()},
                    {"VerticalOffset",Scroll.VerticalOffset()},{"ScrollableHeight",Scroll.ScrollableHeight()},
                    {"Revision",state->Revision},{"CheckpointCount",state->Catalog.at("Checkpoints").size()}};};
                auto SelectAction=[state](wchar_t const* Name)
                {
                    for(auto const& Item:state->Action.Items())
                        if(winrt::unbox_value<winrt::hstring>(Item.as<Controls::ComboBoxItem>().Tag())==Name)
                        {state->Action.SelectedItem(Item);return;}
                    throw winrt::hresult_error(E_FAIL,L"The fixed visual sequence action is missing.");
                };
                winrt::hresult Failure{S_OK};winrt::hstring FailureMessage;
                try
                {
                    if(!AfterScroll)co_await Sequence->Pause(L"01-manager",Snapshot);if(state->Closed)co_return;
                    Step="refresh";SelectAction(L"Refresh");co_await Execute(state);co_await Ui;
                    if(!AfterScroll)co_await Sequence->Pause(L"02-refreshed",Snapshot);if(state->Closed)co_return;
                    Step="scroll-end";Scroll.UpdateLayout();Scroll.ChangeView(nullptr,Scroll.ScrollableHeight(),nullptr,true);
                    if(!AfterScroll)co_await Sequence->Pause(L"03-scrolled",Snapshot);if(state->Closed)co_return;
                    Step="find-current-leaf";
                    std::vector<Controls::TreeViewNode> Nodes;
                    for(auto const& Node:state->Tree.RootNodes())Nodes.push_back(Node);
                    for(std::size_t Index=0;Index<Nodes.size();++Index)
                    {
                        auto Node=Nodes[Index];
                        auto Id=winrt::to_string(winrt::unbox_value<winrt::hstring>(Node.Content().as<Controls::StackPanel>().Tag()));
                        VisitedNodeIds.push_back(Id);if(Id==state->CurrentLeaf)VisualLeaf=Node;
                        for(auto const& Child:Node.Children())Nodes.push_back(Child);
                    }
                    if(!VisualLeaf)throw winrt::hresult_error(E_FAIL,L"The synthetic current-leaf node was not found in the real tree.");
                    Step="realize-current-leaf-container";
                    for(unsigned Wait=0;Wait<100&&!LeafContainer;++Wait)
                    {
                        state->Tree.UpdateLayout();LeafContainer=state->Tree.ContainerFromNode(VisualLeaf).try_as<Controls::TreeViewItem>();
                        if(!LeafContainer){co_await winrt::resume_after(std::chrono::milliseconds(50));co_await Ui;if(state->Closed)co_return;}
                    }
                    if(!LeafContainer)throw winrt::hresult_error(E_FAIL,L"The real UWP current-leaf container was not realized.");
                    Step="select-current-leaf-container";
                    // In Single mode select the actual ListViewItem-derived
                    // container, rather than assuming SelectedNodes is writable
                    // with the same semantics as multi-selection on this OS.
                    LeafContainer.IsSelected(true);state->Tree.UpdateLayout();
                    Step="verify-current-leaf-container";
                    if(!LeafContainer.IsSelected()||state->Tree.NodeFromContainer(LeafContainer)!=VisualLeaf)
                        throw winrt::hresult_error(E_FAIL,L"The real UWP current-leaf container did not retain selection or identity.");
                    Step="set-current-leaf-action";state->SelectNode(VisualLeaf);SelectAction(L"DeleteCurrentLeaf");
                    co_await Sequence->Pause(L"04-current-leaf",Snapshot);if(state->Closed)co_return;
                    Step="open-confirmation";auto Pending=Execute(state); // Actual confirmation; never approve.
                    for(unsigned Wait=0;Wait<100&&(!state->Confirmation||!state->Confirmation.Content().as<Xaml::FrameworkElement>().IsLoaded());++Wait)
                    {co_await winrt::resume_after(std::chrono::milliseconds(50));co_await Ui;if(state->Closed)co_return;}
                    if(!state->Confirmation)throw winrt::hresult_error(E_FAIL,L"The real checkpoint confirmation did not open.");
                    Step="capture-confirmation";co_await Sequence->Pause(L"05-confirmation",Snapshot);if(state->Closed)co_return;
                    // Known app-owned content: invoke only first (Cancel)
                    // button via its actual automation peer and Click handler.
                    auto Panel=state->Confirmation.Content().as<Controls::StackPanel>();
                    auto Buttons=Panel.Children().GetAt(Panel.Children().Size()-1).as<Controls::StackPanel>();
                    auto Cancel=Buttons.Children().GetAt(0).as<Controls::Button>();
                    Step="invoke-real-cancel";CheckpointVisualSequence::InvokeCancel(Cancel);
                    co_await Pending;co_await Ui;
                    Step="verify-cancelled-form";
                    if(state->Busy||state->Confirmation||!state->RunButton.IsEnabled())
                        throw winrt::hresult_error(E_FAIL,L"Cancel did not restore the real checkpoint form.");
                    co_await Sequence->Pause(L"06-cancelled",Snapshot);
                    Sequence->Emit(L"complete",Snapshot());
                }
                catch(winrt::hresult_error const& Error){Failure=Error.code();FailureMessage=Error.message();}
                catch(std::exception const& Error){Failure=winrt::to_hresult();FailureMessage=winrt::to_hstring(std::string(Error.what()).substr(0,1024));}
                catch(...){Failure=winrt::to_hresult();FailureMessage=L"Unknown exception in the fixed synthetic visual sequence.";}
                if(FAILED(Failure))
                {
                    co_await Ui;
                    if(state->Confirmation)state->Confirmation.Hide();
                    auto Result=Snapshot();Result["HResult"]=static_cast<std::uint32_t>(Failure);
                    // Test callback is supplied only by the fixed synthetic
                    // fixture. Bound messages, never dump requests or catalogs.
                    Result["Message"]=winrt::to_string(std::wstring(FailureMessage.c_str(),FailureMessage.size()).substr(0,2048));
                    Sequence->Emit(L"failed",std::move(Result));
                }
            };
            VisualOpened=Current->Dialog.Opened(winrt::auto_revoke,[Weak,Execute,Scroll,Sequence,Drive](auto const&,auto const&)
            {Drive(Weak,Execute,Scroll,Sequence);});
        }
        auto unloaded=Anchor.Unloaded(winrt::auto_revoke,[Weak](auto const&,auto const&)
        {
            if(auto state=Weak.lock())
            {
                if(state->Closed)return;
                state->Closed=true;::SetEvent(state->WindowClosed.get());
                // Standalone mode hosts a Page, not a shown ContentDialog.
                // Unloaded runs inside DesktopWindowXamlSource::Close; do not
                // invoke dialog teardown on that already-closing XAML root.
                if(!state->Standalone)state->Dialog.Hide();
                if(state->Confirmation)state->Confirmation.Hide();
            }
        });
        std::exception_ptr failure;
        auto ownerUi=winrt::apartment_context();
        try
        {
            auto ui=winrt::apartment_context();co_await winrt::resume_background();auto initial=Current->Operations.Read();co_await ui;
            if(!Current->Closed&&Anchor.IsLoaded())
            {
                Current->Fill(std::move(initial));
                Current->Action.IsEnabled(true);Current->Tree.IsEnabled(true);
                Current->Result.Text(Current->Catalog.at("Checkpoints").empty()?Current->Text(L"No checkpoints yet.",L"还没有检查点。"):Current->Text(L"Checkpoint list loaded.",L"检查点列表已加载。"));
                if(Standalone)
                {
                    co_await winrt::resume_on_signal(Current->WindowClosed.get());
                    co_await ui;
                }
                else co_await Current->Dialog.ShowAsync();
            }
        }
        catch(...){failure=std::current_exception();}
        // Read can fail on the worker thread, including while the host closes.
        // All XAML cleanup and coroutine-local releases belong to the UI STA.
        co_await ownerUi;
        Current->Closed=true;
        if(Current->Confirmation)Current->Confirmation.Hide();
        // Closing the window cancels only its UI subscription. Keep the bound
        // operation callbacks and caller's duplicate-dialog guard alive until
        // an already submitted native operation reaches its terminal result.
        if(Current->Busy)
        {
            auto ui=winrt::apartment_context();
            co_await winrt::resume_on_signal(Current->WorkFinished.get());
            co_await ui;
        }
        if(failure)std::rethrow_exception(failure);
    }
}
