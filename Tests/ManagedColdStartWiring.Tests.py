"""Portable static checks of the real local-only cold-start admission chain."""
from pathlib import Path

code = Path(__file__).resolve().parents[1] / "NanaBox"
def read(name):
    return (code / name).read_text(encoding="utf-8-sig")

entry = read("NanaBox.cpp")
server = read("GuestFilesystemInventoryRpcServer.cpp")
client = read("GuestFilesystemInventoryRpcClient.cpp")
service = read("RuntimeService.cpp")
worker = read("RuntimeControl.cpp")
runtime = read("VirtualMachineRuntime.cpp")
protocol = read("GuestFilesystemInventory.idl")
ownership = read("HcsStoppedOwnership.h")
admission = read("NativeColdStartAdmission.h")
ui = entry.split('L"--authorized-start"', 1)[1].split('L"--authorized-guests"', 1)[0]
caller = service.split("NanaBox::RequestDelegatedColdStart", 1)[1].split("NanaBox::ConsumeDelegatedColdStart", 1)[0]
consume = service.split("NanaBox::ConsumeDelegatedColdStart", 1)[1].split("NanaBox::RequestDelegatedNormalShutdown", 1)[0]
supervisor = service.split('if (Action == "DelegatedStart")', 1)[1].split('if (Action == "Start")', 1)[0]
start = runtime.split("NanaBox::VirtualMachineRuntime::Start(", 1)[1].split("NanaBox::VirtualMachineRuntime::", 1)[0]

assert entry.index('L"--authorized-start"') < entry.index('L"runas"')
assert "RequireDelegatedColdStartHostInputsVerified()" in ui
assert "SubmitManagedColdStart" not in ui and "ShellExecute" not in ui
assert "RPC_IF_ALLOW_LOCAL_ONLY" in server and 'L"ncalrpc"' in client and "ManagedColdStart" not in protocol
assert "RuntimeInteractiveUserSid(CallerToken)" in caller
assert "NbgfiServer_ManagedColdStart" not in server
assert caller.index("HcsStoppedOwnership proof") < caller.index('entry["RequestSequence"] = sequence + 1')
assert 'desired.at("SnapshotDigest") != digest' in caller and 'ColdStartService(store).dwProcessId' in caller
assert supervisor.index("Permits(request") < supervisor.index('fresh.at("DelegatedStart")["Dispatched"] = true') < supervisor.index("auto vm = Launch")
assert 'reservation.at("Dispatched").get<bool>()' in supervisor and "StoragePin imagePin(image, false)" in supervisor
assert "RuntimeControlDetail::CreationTime" in consume and "WaitForSingleObject(service.get(), 0)" in consume
assert "RuntimeStorage::ReadProtectedText(path, 16 * 1024 * 1024) != ExactConfiguration" in consume
assert "ManagedColdStartReservation::Consume" in consume and "WorkingDirectory" in consume
assert "ConsumeDelegatedColdStart(AbsolutePath, DelegatedTicket, ReadyEvent, exact)" in worker
assert start.index("Admission::DelegatedColdStartOnly") < start.index("PinColdStartAdmission") < start.index("HcsCreateEmptyGuestStateFile")
assert start.index("m_VmMutex = std::move(Mutex)") < start.index("coldOwnership.reset()")
assert "void VerifyAbsent() const" in ownership and "NativeColdStartAbsent(status" in ownership
assert admission.index("std::forward<Inspect>(inspect)();") < admission.index("proof->VerifyAbsent();") < admission.index("std::forward<Authorize>(authorize)();")
assert start.index("std::make_unique<DelegatedColdStart::ColdStartInputs>") < start.index("VerifyColdStart(*coldContent,*coldConfiguration)")
assert '#include "RuntimeService.OfflineMigration.inl"' in service and 'if(Action=="HcsMigrationOfflinePreflight")return ExecuteOfflineMigrationPreflight(Store,Request);' in service
print("20 managed cold-start source-wiring checks passed")
