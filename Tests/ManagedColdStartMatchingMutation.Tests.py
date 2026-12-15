"""Pin the persisted-row refusal before matching-row mutations."""
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "NanaBox"
def read(name):
    return (root / name).read_text(encoding="utf-8-sig")

src = read("RuntimeService.cpp")
guard = "RequireNoPersistedDelegatedColdStart"
def section(a,b):
    return src.split(a, 1)[1].split(b, 1)[0]

generic = section('if (Action == "Start" || Action == "Stop" || Action == "Policy" || Action == "Unregister")',
                  'throw winrt::hresult_invalid_argument(L"Unknown runtime service operation.")')
assert generic.index(guard + "(row)") < generic.index("RequireParentQuiescent")
assert generic.index(guard + "(Entry)") < generic.index('Entry["Policy"] =') < generic.index('Entry["PendingAction"] = Action')
assert 'erase("DelegatedStart")' not in generic
assert generic.index('Entry["PendingAction"] = Action') < generic.index("Wake(Store)")
patch = section("void Patch(", "ServiceHandle OpenManager")
assert patch.index(guard) < patch.index("Change(Vm)")
remove = section("void UnregisterStoppedProfile", "void Supervise")
assert remove.index(guard + "(profile)") < remove.index("RequireProtectedStorage(snapshot)")
assert remove.index(guard + "(*entry)") < remove.index("machines.erase(entry)")
stop = section("NanaBox::RequestDelegatedNormalShutdown", "NanaBox::DiscoverRuntimeServiceMachines")
assert stop.index(guard) < stop.index("Adopt(") < stop.index('(*entry)["RequestSequence"] =')
grant = section('if (Action == "ManagedPowerGrantRead"', 'if(Action=="HcsHostedParentResolve")')
assert grant.index("if (!read) " + guard) < grant.index("result = Change(")
register = section('if (Action == "Register")', 'if (Action == "ApproveGuestFilesystemAccess"')
assert register.index(guard) < register.index('Entry["Policy"] = Policy')
approve = section('if (Action == "ApproveGuestFilesystemAccess"', 'if (Action == "Start" || Action == "Stop" || Action == "Policy"')
assert approve.index(guard) < approve.index('Entry["GuestFilesystemApproval"] = Approval')
refresh = read("RuntimeServiceRefresh.inl")
assert refresh.index(guard) < refresh.index("stopped(selected)") < refresh.index("HcsStoppedOwnership")
assert refresh.index("stopped(entry)") < refresh.index("WriteAllTextToUtf8TextFile")
clone = read("RuntimeService.Clone.h")
assert clone.index(guard) < clone.index("auto snapshot=store.Root") < clone.index("if(item!=profile)")
print("14 matching-row guard / clean-flow source checks passed")
