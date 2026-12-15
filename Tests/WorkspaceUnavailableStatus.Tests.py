"""Verify that uncertain workspace state is not described as stopped."""
from pathlib import Path
src = (Path(__file__).resolve().parents[1] / "NanaBox/QuickStartPage.cpp").read_text(encoding="utf-8-sig")
actions = src.split("void QuickStartPage::UpdateWorkspaceActions()", 1)[1].split("std::wstring QuickStartPage::BrowseWorkspace", 1)[0]
assert 'bool Stopped = Managed && Found->RuntimeState == "Stopped";' in actions
assert 'else if (Managed && Found->RuntimeState == "Unknown")' in actions
assert actions.index("!Found->RuntimeDiagnostic.empty()") < actions.index("WorkspaceSelectedStateUnavailable")
assert 'this->m_DefaultDesktopFilesystemBackend &&\n            !this->m_ServiceInventoryComplete)' in actions
assert "WorkspaceStartInventoryBlocked" in actions
connect = src.split("void QuickStartPage::ConnectWorkspaceButtonClick", 1)[1].split("void QuickStartPage::StartWorkspaceButtonClick", 1)[0]
assert 'found->RuntimeState == "Stopped" ? L"WorkspaceConnectStopped"' in connect
assert 'L"WorkspaceConnectTransition" : L"WorkspaceConnectStateUnavailable"' in connect
assert connect.index("WorkspaceConnectStateUnavailable") < connect.index("return;") < connect.index("this->LaunchWorkspace(path);")
print("8 workspace unavailable-state source checks passed")
