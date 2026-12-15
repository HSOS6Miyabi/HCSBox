"""Check protected grant, transport and worker admission wiring without any live VM."""
from pathlib import Path

base = Path(__file__).resolve().parents[1] / "NanaBox"
read = lambda file: (base / file).read_text(encoding="utf-8-sig")
service = read("RuntimeService.cpp")
route = service.split("nlohmann::json NanaBox::RequestDelegatedNormalShutdown", 1)[1].split(
    "nlohmann::json NanaBox::ReadRuntimeGuestFilesystemInventory", 1
)[0]
edit = service.split("Json Edit(", 1)[1].split("void Patch(", 1)[0]
server = read("GuestFilesystemInventoryRpcServer.cpp")
rpc = server.split('extern "C" error_status_t NbgfiServer_ManagedShutdown', 1)[1]
client = read("GuestFilesystemInventoryRpcClient.cpp").split("RPC_STATUS StartManagedShutdown", 1)[1]
worker = read("RuntimeControl.cpp").split('if (Command == "DelegatedShutdown")', 1)[1].split(
    'if(Command=="VirtualPci")', 1
)[0]
protocol = read("RuntimeControlProtocol.h")
main = read("NanaBox.cpp")
ui = main.split('L"--authorized-shutdown"', 1)[1].split('L"--authorized-guests"', 1)[0]

assert "RPC_IF_ALLOW_LOCAL_ONLY" in server and 'L"ncalrpc"' in server
assert '"ncalrpc"' in client and "RPC_C_AUTHN_LEVEL_PKT_PRIVACY" in client and "WinLocalSystemSid" in client
assert "CallerToken(Binding)" in rpc and "RuntimeInteractiveUserSid(CallerToken)" in route
assert "SubjectSid" not in rpc and "ExecuteRuntimeServiceAction" not in rpc
runtime = read("VirtualMachineRuntime.cpp").split("::RequestShutdown(", 1)[1].split("::ForcePowerOff(", 1)[0]
assert "HcsLayers::Store>" not in route and runtime.index("ParentMutationGuard") < runtime.index("VerifyAdmission();")
assert "RequestSequence" in route and route.index("sequence + 1") < route.index("RequestRuntimeControlFromOwner")
assert edit.index("WriteAllTextToUtf8TextFile") < edit.index("AfterCommit()")
assert route.count("Permits(") == 2 and 'if (CheckCancellation) CheckCancellation();' in route
assert '{"Command", "DelegatedShutdown"}' in route and "ForcePowerOff" not in route and "Wake(" not in route
assert 'limits.at("SubmitBeforeTick")' in worker and 'limits.at("ExpiresUnix")' in worker
assert worker.index("Runtime.IsPowerTransitionPending()") < worker.index("Runtime.RequestShutdown(verify)")
assert 'bool DelegatedShutdown = Command == "DelegatedShutdown";' in protocol and 'if (DelegatedShutdown)' in protocol
assert main.index('L"--authorized-shutdown"') < main.index('L"runas"')
assert ui.index("MB_DEFBUTTON2") < ui.index("SubmitManagedShutdown") and "ShellExecute" not in ui
assert ui.count("SubmitManagedShutdown") == 1 and "check the guest" in ui.lower()
assert runtime.count("if (VerifyAdmission) VerifyAdmission();") == 3
assert 'WaitForSingleObject(submittingService.get(), 0)' in worker and '"ServiceCreationTime"' in route
print("17 managed shutdown source-wiring checks passed")
