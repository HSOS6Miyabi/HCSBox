"""Verify that uncertain workspace state is not described as stopped."""
from pathlib import Path
src = (Path(__file__).resolve().parents[1] / "NanaBox/QuickStartPage.cpp").read_text(encoding="utf-8-sig")
actions = src.split("void QuickStartPage::UpdateWorkspaceActions()", 1)[1].split("std::wstring QuickStartPage::BrowseWorkspace", 1)[0]
assert 'bool Stopped = Managed && Found->RuntimeState == "Stopped";' in actions
# A failed inventory refresh invalidates managed and standalone observations.
assert 'else if (Selected && Found->RuntimeState == "Unknown")' in actions
assert 'bool Connect = Selected && (Found->RuntimeState == "Running" || Found->RuntimeState == "Paused");' in actions
assert 'WorkspaceConnectButton().IsEnabled(::NanaBox::WorkspaceRefresh::CanConnect(Valid, Busy,' in actions
assert 'Managed ? Stopped && Found->PendingAction.empty() :' in actions
assert 'Found->RuntimeState.empty() && this->m_ConfigurationFilePath != nullptr' in actions
assert actions.index("!Found->RuntimeDiagnostic.empty()") < actions.index("WorkspaceSelectedStateUnavailable")
assert 'this->m_DefaultDesktopFilesystemBackend &&\n            !this->m_ServiceInventoryComplete)' in actions
assert "WorkspaceStartInventoryBlocked" in actions
connect = src.split("void QuickStartPage::ConnectWorkspaceButtonClick", 1)[1].split("void QuickStartPage::StartWorkspaceButtonClick", 1)[0]
assert 'bool pending = this->m_WorkspaceAction || (selected && found->Managed && !found->PendingAction.empty());' in connect
assert 'CanConnect(found->Valid, pending, found->RuntimeState)' in connect
assert 'pending ? L"WorkspaceActionPending"' in connect
assert 'found->RuntimeState == "Stopped" ? L"WorkspaceConnectStopped"' in connect
assert 'L"WorkspaceConnectTransition" : L"WorkspaceConnectStateUnavailable"' in connect
assert connect.index("WorkspaceConnectStateUnavailable") < connect.index("return;") < connect.index("this->LaunchWorkspace(path);")
print("12 workspace unavailable-state source checks passed")

# Exercise the contracts between the portable policy, discovery and the actual page.
import xml.etree.ElementTree as ET
root = Path(__file__).resolve().parents[1] / "NanaBox"
refresh = src.split("QuickStartPage::RefreshWorkspaces(bool Force)", 1)[1].split("void QuickStartPage::ReloadWorkspaceScopes", 1)[0]
assert refresh.index("WorkspaceActionReceipt::CompletionSignal(this->m_WorkspaceAction)") < refresh.index("co_await winrt::resume_background()")
assert refresh.index("if (Scope != this->m_ActiveFolder)") < refresh.index("if (Failed)") < refresh.index("this->RenderWorkspaces(SelectedPath, InitialPopulation)") < refresh.index("Observation.MayRetire(")
assert "std::wstring SelectedPath;" in refresh
assert "PreviousPath.empty()" in refresh
assert refresh.index("InitialPopulation = ScopeChanged || !this->m_HasRenderedWorkspacePopulation") < refresh.index("this->m_Workspaces = std::move(Records)")
assert refresh.index("this->RenderWorkspaces(SelectedPath, InitialPopulation)") < refresh.index("this->m_LastRenderedScope = Scope")
assert "m_HasRenderedWorkspacePopulation = InitialPopulation" in refresh
assert "if (Replacement != Records.end()) SelectedPath = Replacement->Path;" in refresh
assert "FindUniqueMatch(" in refresh
assert "FindUniqueMatch(Records.begin(), Records.end(), matchesIdentity)" in refresh
assert "std::none_of(Records.begin(), Records.end(), matchesIdentity)" in refresh
assert "FindUniqueMatch(Records.begin(), Records.end(), matchesSource)" in refresh
assert "SamePath(Entry.Path, SelectedPath)" in refresh
assert "SelectedPath.clear();" in refresh
assert "this->RenderWorkspaces(SelectedPath, InitialPopulation)" in refresh
render = src.split("void QuickStartPage::RenderWorkspaces(", 1)[1].split("void QuickStartPage::UpdateWorkspaceActions()", 1)[0]
assert "Previous = SelectedPath ? *SelectedPath : this->SelectedWorkspacePath()" in render
assert '!Previous.empty() && ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Previous)' in render
assert "!SelectFirstWhenMissing && !Previous.empty()" in render
assert "FindUniqueMatch(this->m_Workspaces.begin(), this->m_Workspaces.end()" in render
assert "Previous.clear();" in render
assert "RenderedSelectableSelection(Count, SelectedIndex, FirstSelectableIndex, SelectFirstWhenMissing)" in render
assert render.index("RequiresCardRebuild(") < render.index("m_RenderedWorkspaceCards.reset()") < render.index("List.Items().Clear()") < render.index("m_RenderedWorkspaceCards = std::move(desired)")
assert render.index("RequiresSelectionUpdate(") > render.index("m_RenderedWorkspaceCards = std::move(desired)")
assert render.index("UpdateWorkspaceActions()") > render.index("RequiresSelectionUpdate(")
for projection in ("Path", "Title", "Location", "Icon", "Description", "AutomationId", "AutomationName", "Tooltip", "Selectable"):
    assert f"card.{projection}" in render
assert "desired.Query = this->WorkspaceSearchBox().Text().c_str()" in render
assert "desired.Language = ::GetUserDefaultUILanguage()" in render
assert "Item.IsEnabled(card.Selectable)" in render
assert render.index("++pathCounts[Entry.Path]") < render.index("if (!Search.empty()")
assert "pathCounts.at(Entry.Path) == 1" in render
assert "CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN" in render
assert '{L"WorkspaceSelectionAmbiguous", L"Multiple workspace records share this path; selection unavailable."' in src
assert "card.Selectable && !Previous.empty()" in render
assert "FindUniqueMatch(this->m_Workspaces.begin(), this->m_Workspaces.end()" in actions
assert "if (Ambiguous) diagnostic = ::WelcomeText(L\"WorkspaceSelectionAmbiguous\").c_str();" in actions
assert "WorkspaceSelectionAmbiguous" in render
assert "m_WorkspaceActionCompletedAt" not in src and "m_WorkspaceRpcCompleted" not in src
worker = src.split("winrt::fire_and_forget RunManagedWorkspaceAction(", 1)[1].split("bool QuickStartPage::BeginManagedWorkspaceAction", 1)[0]
assert "Dispatcher" not in worker and "Receipt->Publish(std::move(Reply))" in worker
assert "Page->IsLoaded() && Page->CompleteWorkspaceAction()" in src
complete = src.split("bool QuickStartPage::CompleteWorkspaceAction() noexcept", 1)[1].split("void QuickStartPage::ReportWorkspaceActionError", 1)[0]
assert complete.index("receipt->TryTakeResult()") < complete.index("ShowErrorMessageDialog") < complete.index("receipt->MarkDelivered()") < complete.index("this->RefreshWorkspaces(true)")
start = src.split("void QuickStartPage::StartWorkspaceButtonClick", 1)[1].split("void QuickStartPage::RefreshWorkspaceConfigurationClick", 1)[0]
assert "m_LaunchAdmission.Acquire(identity, WorkspaceActionReceipt::CompletionSignal(receipt))" in start
assert "if (!this->BeginManagedWorkspaceAction" in start
assert 'Managed && !Found->PendingAction.empty()' in actions
assert "ServiceFailures.CachedResult(entry.ServiceName)" in refresh and 'L"CachedState", entry.ServiceName' in refresh
assert 'diagnostic.at("WorkerHResult")' in refresh and 'L"SnapshotRead", entry.ServiceName' in refresh
assert 'timeout && stage == L"WorkspaceAction" ? L"WorkspaceActionTimeout"' in src
assert refresh.index("ManagedConfigurationPaths.push_back(entry.SourcePath)") < refresh.index("!InScope(entry.SourcePath)")
assert 'entry.RuntimeState = "Unknown";' in refresh and "InventoryDiagnostic.empty()) entry.RuntimeDiagnostic" not in refresh
launch = src.split("void QuickStartPage::LaunchWorkspace(", 1)[1].split("void QuickStartPage::OpenWorkspaceSettings", 1)[0]
# Direct launch through Browse shares the same pre-connection pending/valid guard.
assert 'bool pending = this->m_WorkspaceAction || (selected->Managed && !selected->PendingAction.empty());' in launch
assert launch.index("CanConnect(selected->Valid, pending, selected->RuntimeState)") < launch.index("RuntimePresence::Discover()") < launch.index("CreateProcessW(")
assert launch.index("WorkspaceActionPending") < launch.index("RuntimePresence::Discover()")
assert launch.index("this->m_ManagedConfigurationPaths.begin()") < launch.index("!this->m_ServiceInventoryComplete") < launch.index("this->m_LaunchAdmission.Acquire")
# Direct launch through Browse also fails closed for a selected unknown card.
unknown = launch.index('if (selected != this->m_Workspaces.end() && selected->RuntimeState == "Unknown")')
assert launch.index("!this->m_ServiceInventoryComplete") < unknown < launch.index("this->m_LaunchAdmission.Acquire")
assert "throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY)" in launch[unknown:launch.index("this->m_LaunchAdmission.Acquire")]
standalone = launch.index("CanLaunchStandalone(selected->RuntimeState)")
assert unknown < standalone < launch.index("this->m_LaunchAdmission.Acquire")
assert "WorkspaceConnectTransition" in launch[standalone:launch.index("this->m_LaunchAdmission.Acquire")]
assert 'if (!found->Valid || found->RuntimeState != "Stopped" || !found->PendingAction.empty()) return;' in start
service = (root / "RuntimeService.cpp").read_text(encoding="utf-8-sig").split("NanaBox::DiscoverRuntimeServiceMachines()", 1)[1]
assert service.index("WorkspaceRefresh::StatusBudget(") < service.index("if (!budget)") < service.index('Control(worker, "Status", budget)') < service.index('row["StateVerified"] = true')
for language in ("en", "zh-Hans"):
    resources = ET.parse(root / "Strings" / language / "QuickStartPage.resw")
    for key in ("WorkspaceActionTimeout", "WorkspaceSnapshotUnavailable"):
        values = resources.findall(f"./data[@name='{key}']/value")
        assert len(values) == 1 and values[0].text and values[0].text in src
print("Workspace refresh, admission and localized diagnostic wiring checks passed")
