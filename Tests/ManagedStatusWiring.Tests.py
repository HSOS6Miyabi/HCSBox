"""Verify the ordinary read-only managed status route without Windows or a VM."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "NanaBox"


def read(name):
    return (ROOT / name).read_text(encoding="utf-8-sig")


def between(text, start, end):
    return text.split(start, 1)[1].split(end, 1)[0]


def ordered(text, *needles):
    offset = 0
    for needle in needles:
        offset = text.index(needle, offset) + len(needle)


main = read("NanaBox.cpp")
status = between(main, 'L"--authorized-shutdown-status"', 'L"--authorized-shutdown"')
assert main.index('L"--authorized-shutdown-status"') < main.index('L"runas"')
for forbidden in ("ShellExecute", "SubmitManagedShutdown", "RequestAll", "CreateFileW"):
    assert forbidden not in status, forbidden
ordered(status, "Count > 4", 'Arguments[3], L"--json"', "ERROR_INVALID_PARAMETER",
        "ManagedStatusRegistrationId(Arguments[2])", "if (Count == 4)")
json_route = between(status, "if (Count == 4)\n", "if (Count == 3 && id.empty())")
ordered(json_route, "GetStdHandle(STD_OUTPUT_HANDLE)", "GetFileType(output)",
        "FILE_TYPE_PIPE", "FILE_TYPE_DISK", "return ERROR_INVALID_HANDLE",
        "if (id.empty())", "Report::Unconfirmed::Availability", "exitCode = ERROR_NOT_READY",
        "else try", "InspectManagedShutdown(id)", "::WriteFile(output")
assert "PromptManagedStatusRegistrationId" not in json_route
assert status.count("InspectManagedShutdown(id)") == 2
ordered(status, "if (Count == 3 && id.empty())", "if (Count == 2)",
        "PromptManagedStatusRegistrationId(Chinese)", "if (!chosen) return ERROR_CANCELLED",
        "id = std::move(*chosen)", "InspectManagedShutdown(id)")

dialog = read("ManagedStatusDialog.h")
ordered(dialog, "WM_INITDIALOG", "WM_CLOSE", "EndDialog(window,IDCANCEL)",
        "LOWORD(command)!=IDOK", "ManagedStatusRegistrationId(", "if(!state->Id.empty())",
        "EndDialog(window,IDOK)")
for forbidden in ("InspectManagedShutdown", "SubmitManagedShutdown", "ShellExecute", "RequestAll"):
    assert forbidden not in dialog, forbidden
assert "MAKEINTRESOURCEW(IDD_MANAGED_STATUS)" in dialog
resources = read("NanaBoxResources.rc")
ids = read("NanaBoxResources.h")
for key in ("IDD_MANAGED_STATUS", "IDC_MANAGED_STATUS_ID", "IDC_MANAGED_STATUS_LABEL", "IDC_MANAGED_STATUS_ERROR"):
    assert f"#define {key}" in ids and key in resources and key in dialog
assert 'DEFPUSHBUTTON   "Cancel",IDCANCEL' in resources

client = read("GuestFilesystemInventoryRpcClient.cpp")
inspect = between(client, "::InspectManagedShutdown(std::wstring", "::SubmitManagedShutdown(")
ordered(inspect, "NBGFI_SHUTDOWN target{}", "target.ManagedId = winrt::guid(VmId)",
        "target.Inspect = 1", "CallManagedShutdown(target)")
assert "GrantRevision" not in inspect.split("CallManagedShutdown(target)", 1)[0]
server = read("GuestFilesystemInventoryRpcServer.cpp")
ordered(server, "bool inspect = Input->Inspect != 0;", "auto token = CallerToken(Binding)",
        "RequestDelegatedNormalShutdown(handler->Root, handler->Name, token.get(), request, inspect")
broker = read("RuntimeService.cpp")
route = between(broker, "nlohmann::json NanaBox::RequestDelegatedNormalShutdown",
                "nlohmann::json NanaBox::ReadRuntimeGuestFilesystemInventory")
ordered(route, 'Control(worker, "Status", 1000)', "if (!Permits(", "if (!Inspect)",
        '["RequestSequence"] = sequence + 1;', "if (Inspect) return;",
        "RequestRuntimeControlFromOwner")
report = read("ManagedShutdownReport.h")
assert report.count('{"RequestSent",false}') == 2
uncertain = report.split("Json Unknown", 1)[1]
assert all(field not in uncertain for field in ("VmId", "RuntimeId", "Generation", "GrantRevision"))
print("Managed status dialog, JSON, and read-only broker source wiring passed")
