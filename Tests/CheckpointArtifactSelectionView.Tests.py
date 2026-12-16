"""Verify that the reclamation UI sends only an explicit reviewed selection."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
view = (root / "NanaBox/CheckpointArtifactManagerView.h").read_text(encoding="utf-8-sig")
fill = view.split("void Fill(Json analysis)", 1)[1].split("IAsyncAction Run", 1)[0]
assert fill.index("Candidates.clear();Rows.Children().Clear()") < fill.index("row.IsChecked(false)")
assert "complete&&!Selected().empty()" in view
assert 'if(action=="ReclaimArtifacts")request=BuildReviewedCheckpointArtifactReclaimRequest(Analysis,Selected())' in view
assert 'DefaultButton(Controls::ContentDialogButton::Close)' in view
assert "Candidates.clear();Rows.Children().Clear();Result.Text(failure)" in view
print("Checkpoint artifact review starts unselected and binds the submitted subset to its census")
