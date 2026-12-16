"""The settings review uses read-only SCM evidence before a service mutation."""
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "NanaBox"
service = (root / "RuntimeService.cpp").read_text(encoding="utf-8-sig")
view = (root / "NativeRuntimeLifecycleView.h").read_text(encoding="utf-8-sig")

def section(text, start, end):
    return text.split(start, 1)[1].split(end, 1)[0]

discover = section(service, "nlohmann::json NanaBox::DiscoverRuntimeServiceMachines()", '#include "RuntimeService.Clone.h"')
assert "SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS" in discover
assert discover.index("ValidateServiceRegistration(store, service.get())") < discover.index("auto state = ServiceState(service.get())")
assert discover.index("::QueryFullProcessImageNameW") < discover.index("confirmed.dwProcessId == pid") < discover.index("liveImageMatches = ::_wcsicmp")
assert 'capabilities.at("CreationTime")' in discover and 'liveImageMatches == true && capabilities' in discover
assert discover.index("serviceRows.push_back") > discover.index('auto const& profile : data.at("Machines")')
assert '{"Services", std::move(serviceRows)}' in discover
assert "SERVICE_START" not in discover and "ControlService(" not in discover and "StartServiceW(" not in discover

fill = section(view, "void Fill(Json const& inventory)", "winrt::fire_and_forget Run(")
assert fill.index('Scope={{"ServiceName","NanaBox.Runtime"}}') < fill.index("if(!match.is_null())")
assert fill.index("FindMachine(inventory,Configuration)") < fill.index("FillService(inventory)")
preview = section(view, "void FillService", "static Json FindMachine")
assert preview.index("Id.empty() && !complete") < preview.index("FindService(inventory, Scope)")
assert "RuntimeServicePreflight::Allowed" in preview
assert "ServiceActions.Install" in view and "ServiceActions.Upgrade" in view
run = section(view, "winrt::fire_and_forget Run(", "void Confirmation(")
assert run.index("auto reviewedService = ServiceEvidence;") < run.index("winrt::resume_background()")
assert run.index('auto current = Execute({{"Action","Discover"}})') < run.index("!sameBinding") < run.index("Execute(request)")
assert "FindService(current, memoryScope) != reviewedService" in run
assert 'machine.at("Id") == memoryId' in run
confirm = section(view, "void Confirmation(", "void Build()")
assert confirm.index("flyout.Opening") < confirm.index("*review=self->ServiceReview") < confirm.index("*review!=self->ServiceReview") < confirm.index("self->Run(action)")
assert "Updating the desktop package does not restart this service or its workers" in view
print("Runtime service preflight wiring checks passed")
