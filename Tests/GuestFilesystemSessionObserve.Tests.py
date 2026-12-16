"""Keep desktop status observations out of provider lifecycle paths."""
from pathlib import Path

source = (Path(__file__).resolve().parents[1] /
          "GuestTool/GuestFilesystemSessionAgent.cpp").read_text(encoding="utf-8-sig")
observe = source.split("Json ObserveInventory(", 1)[1].split("void Reconcile(", 1)[0]
assert "Session::FindMapping(Owner," in observe and "RefreshStatus(observed,true)" in observe
assert "ObserveSuppressed" in observe and 'observed.Phase!="Ready"' in observe
for mutation in ("SetEvent(", "StopEntry(", "StartBootstrap(", "Suppress(", "Reconcile(", "RegSetValueExW("):
    assert mutation not in observe, mutation
dispatch = source.split('bool const observeOnly=action=="List"||action=="Status";', 1)[1]
assert dispatch.index("if(!observeOnly)::SetEvent") < dispatch.index("RequestAll")
assert dispatch.index("RequestAll") < dispatch.index("std::lock_guard lock(Gate)")
assert dispatch.index("if(observeOnly)return ObserveInventory") < dispatch.index("Suppress(selected,true)")
assert dispatch.index("if(observeOnly)return ObserveInventory") < dispatch.index("Reconcile(inventory)")
print("WinFsp observational List/Status boundaries passed")
