"""Verify explicit DDA inspection and stale row invalidation wiring."""
from pathlib import Path
s = (Path(__file__).resolve().parents[1] /
     "NanaBox/VirtualPciView.h").read_text(encoding="utf-8-sig")
row = s.split("winrt::fire_and_forget InspectSelected", 1)[1].split("void AddFunction", 1)[0]
assert row.count('{"Action","Inspect"}') == 1 and '{"InstanceId",id}' in row
assert "AdmissionStatus" not in row and "Presentation::Current" in row
assert row.index("Presentation::Current") < row.index("row->InspectionStatus.Text(winrt::hstring(text))")
show = s.split("void Show(", 1)[1].split("VirtualPciConfiguration Read", 1)[0]
assert "if(navigationChanged)" in show and "++row->InspectionTicket" in show
assert 'row->InspectionStatus.Text(L"")' in show
assert "inspect.Click([this,weak](auto const&,auto const&){InspectSelected(weak);})" in s
print("DDA per-row inspection preserves global status and discards stale navigation replies")

manager = (Path(__file__).resolve().parents[1] /
           "NanaBox/VirtualPciLiveManager.h").read_text(encoding="utf-8-sig")
inspect = manager.split('if(action=="Inspect")', 1)[1].split('if(action=="ForcePowerOff")', 1)[0]
assert 'Record.at("Request").at("InstanceId")' in inspect
assert "VirtualPciSelectedPublication(selected,journalInstance,phase,Dirty)" in inspect
assert 'evidence["PublicationState"]=publication' in inspect
assert "ConfigurationCommitUnconfirmed" in row and "FinalJournalPublicationUnconfirmed" in row
print("Selected PCI publication evidence is sourced from the exact owner journal request")
