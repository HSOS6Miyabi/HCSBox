"""Check the recovery view uses the same non-throwing evidence reader as the advice model."""
from pathlib import Path

src = (Path(__file__).resolve().parents[1] / "NanaBox" /
       "NativeCheckpointManagerView.h").read_text(encoding="utf-8-sig")
view = src.split("void ShowRecovery()", 1)[1].split("bool stoppedRecoveryGuidance", 1)[1]
view = view.split('report+=Text(L"\\nReason: "', 1)[0]
assert 'CheckpointRecoveryReportedFlag(recovery,"CanAttemptStoppedRecovery")' in view
assert 'CheckpointRecoveryReportedFlag(recovery,"OnlineThawFence")' in view
assert 'OnlineThawCatalogEvidenceText(recovery)' in view
assert 'DescribeCheckpointOnlineThawAdvice(recovery)' in view
assert 'recovery.value("CatalogCutEvidence"' not in view
assert 'recovery.value("CanAttemptStoppedRecovery"' not in view
assert "case Advice::PreserveConflict" in view and "if(stoppedRecoveryGuidance)" in view
print("PASS: malformed online thaw evidence reaches conservative UI guidance")
