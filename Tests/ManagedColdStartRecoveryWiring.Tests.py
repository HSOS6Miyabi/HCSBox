"""Verify the local disabled delegated-launch recovery wiring."""
from pathlib import Path

base = Path(__file__).resolve().parents[1] / "NanaBox"
service = (base / "RuntimeService.cpp").read_text(encoding="utf-8-sig")
worker = (base / "RuntimeControl.cpp").read_text(encoding="utf-8-sig")
launch = service.split("Worker Launch(", 1)[1].split("bool Adopt(", 1)[0]
reconcile = service.split("auto RecoverOwners", 1)[1].split("State.Report(SERVICE_RUNNING)", 1)[0]
exact_adopt = service.split("bool Adopt(", 1)[1].split("bool PossibleOwnedWorker", 1)[0]
supervisor = service.split('if (Action == "DelegatedStart")', 1)[1].split('if (Action == "Start")', 1)[0]
consume = service.split("void NanaBox::ConsumeDelegatedColdStart", 1)[1].split(
    "nlohmann::json NanaBox::RequestDelegatedNormalShutdown", 1
)[0]

assert launch.index("ColdLaunchRecord(*delegated)") < launch.index("CREATE_NO_WINDOW")
assert launch.index("ColdLaunchStage::Invoking") < launch.index("::CreateProcessW") < launch.index("ColdLaunchStage::Rejected")
assert launch.index("ColdLaunchStage::Spawned") < launch.index("GetProcessTimes") < launch.index("delegated->Creation")
assert 'workerProfile.at("ProcessId")' in supervisor and 'fresh["LastError"] = ""' in supervisor
assert "ResolveFailure" in supervisor and "Reconnecting.insert_or_assign" in supervisor
assert "if (PersistedDelegatedColdStart(Vm)) continue;" in service
assert 'status.at("DelegatedLaunchTicket")' in exact_adopt and 'status.at("DelegatedLaunchReady")' in exact_adopt
assert 'status.at("ProcessCreationTime")' in exact_adopt and "MatchesOwner(expected, observed)" in exact_adopt
assert "ApplyStartupPolicy && Adopt" in reconcile
branch = reconcile.split('if (Profile.contains("DelegatedLaunch"))', 1)[1].split('if (Adopt(State.Store, Profile, Existing))', 1)[0]
assert "ConfirmForcedStop" not in branch and 'Delayed[' not in branch
assert consume.index("RequireDelegatedColdStartHostInputsVerified") < consume.index("ManagedColdStartReservation::Consume")
assert "ReadyEvent, exact" in worker and "delegatedConfig.reset()" in worker
assert 'HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)' in service.split("void NanaBox::RequireDelegatedColdStartHostInputsVerified()",1)[1].split(
    "RequestDelegatedColdStart",1)[0]
print("13 managed cold-start recovery wiring checks passed; execution remains disabled")
