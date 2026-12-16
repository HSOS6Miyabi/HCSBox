"""Check the host and UI boundaries for an unacknowledged maintenance request."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
host = (root / "NanaBox/GuestPackageManage.h").read_text(encoding="utf-8-sig")
view = (root / "NanaBox/GuestPackageView.h").read_text(encoding="utf-8-sig")

def ordered(source, *tokens):
    offset = 0
    for token in tokens:
        offset = source.index(token, offset) + len(token)

ordered(host, 'action != "Query")', 'auto current=Resolve()', 'UnconfirmedInstance != current',
        'ManageGuestPackage(runtime,"Query"', 'current != Resolve()', 'info["MaintenanceUnconfirmed"]')
ordered(host, 'UnconfirmedInstance = current;', 'GuestMaintenanceAccepted(',
        'ManageGuestPackage(runtime,action,platform,archive.wstring())', 'current == Resolve()',
        'unknown["MaintenanceUnconfirmed"]=true;', 'return unknown;', 'UnconfirmedInstance=nullptr;')
assert host.count('ManageGuestPackage(runtime,action,platform,archive.wstring())') == 1
ordered(view, 'MaintenanceUnconfirmed && action != "Query"', 'execute(action, argument)',
        'MaintenanceUnconfirmed |= unconfirmed', 'AwaitingResult = pending || view->MaintenanceUnconfirmed')
assert 'Eject.IsEnabled(!Busy && !MaintenanceUnconfirmed)' in view
for result in ('Success', 'Failed'):
    assert f'!view->MaintenanceUnconfirmed && lastResult == "{result}"' in view
print("Unconfirmed maintenance: one dispatch, exact-runtime readback, no retry or stale completion")
