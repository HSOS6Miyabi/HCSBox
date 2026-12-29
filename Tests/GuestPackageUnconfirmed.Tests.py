"""Check the host and UI boundaries for an unacknowledged maintenance request."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
host = (root / "NanaBox/GuestPackageManage.h").read_text(encoding="utf-8-sig")
view = (root / "NanaBox/GuestPackageView.h").read_text(encoding="utf-8-sig")

def ordered(source, *tokens):
    offset = 0
    for token in tokens:
        offset = source.index(token, offset) + len(token)

ordered(host, 'action != "Query" && !inspectMedia)', 'auto current=Resolve()', 'UnconfirmedInstance != current',
        'ManageGuestPackage(runtime,"Query"', 'current != Resolve()', 'info["MaintenanceUnconfirmed"]')
ordered(host, 'UnconfirmedInstance = current;', 'GuestMaintenanceAccepted(',
        'ManageGuestPackage(runtime, action, platform, archive.wstring())', 'current == Resolve()',
        'unknown["MaintenanceUnconfirmed"]=true;', 'return unknown;', 'UnconfirmedInstance=nullptr;')
assert host.count('ManageGuestPackage(runtime, action, platform, archive.wstring())') == 1
ordered(view, 'MaintenanceUnconfirmed || view->MaintenanceReceiptPending || view->MediaUnconfirmed)', 'execute(action, argument)',
        'MaintenanceUnconfirmed |= unconfirmed', 'AwaitingResult = pending || view->MaintenanceUnconfirmed || view->MaintenanceReceiptPending')
# Even if Unloaded/revision invalidates presentation, positive pending
# evidence must be latched before either early return.
ordered(view, 'view = weak.lock();', 'view->Busy = false;',
        'view->AwaitingResult = RetainGuestMaintenanceWait(',
        'view->AwaitingResult, success, pending,',
        'view->MaintenanceUnconfirmed, view->MaintenanceReceiptPending);',
        'if (!view->Loaded) co_return;', 'if (revision != view->Revision)',
        'if (success && action == "Query")')
assert 'Eject.IsEnabled(!Busy && !MediaUnconfirmed && !MaintenanceUnconfirmed && !MaintenanceReceiptPending)' in view
for result in ('Success', 'Failed'):
    assert f'!view->MaintenanceUnconfirmed && receiptState.empty() && !view->MaintenanceReceiptPending && lastResult == "{result}"' in view
ordered(host, 'ReceiptInstance != current', 'ReadGuestPackageReceipt(runtime, ReceiptId, ReceiptOperation)',
        'MatchGuestMaintenanceReceipt(', 'current != Resolve()', 'info["MaintenanceReceiptState"]')
assert 'if (!reply.contains("ReceiptId")) return true; // Older installed agent.' in host
assert 'state != GuestMaintenanceReceiptState::Unknown' in host
assert 'if (receiptState == "Success" || receiptState == "Failed") view->MaintenanceReceiptPending = false;' in view
print("Unconfirmed maintenance: one dispatch, exact-runtime readback, no retry or stale completion")
