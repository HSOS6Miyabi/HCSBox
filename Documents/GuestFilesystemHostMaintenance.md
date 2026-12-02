# Host support repair and removal

Host support maintenance is separate from per-VM authorization, ordinary
inventory and the runtime service's VM lifecycle. The administrative interface
accepts only `Repair` and `Uninstall`. It does not accept a program, arguments,
file path, runtime store, user SID, profile or VM identity supplied by the caller.
The existing production runtime service hosts the interface; no additional
persistent SYSTEM service is installed for maintenance.

The interface uses official MIDL-generated local RPC with Windows authentication
and packet privacy. Its server checks the kernel-reported local client process,
impersonates the RPC caller to retain its effective token, and compares that
token with the actual process's primary token. Both must be unrestricted,
elevated administrators outside an app container, with the same SID, logon
authentication identifier and session. The client's executable must be the
protected installed host image. The service reverts impersonation before
maintenance and retains the process, tokens and image guards for the operation.
The ordinary inventory interface keeps its existing ordinary-user policy; it
does not fall back to SYSTEM inventory or this administrative channel.

The frontend invokes a fixed maintenance CLI in the protected installed image
through Windows elevation. A missing/stopped runtime service requires its
explicit normal installation/start workflow. Maintenance does not silently
start a different service, select another runtime directory or create a SYSTEM
helper with caller-controlled arguments. A timed-out frontend does not forcibly
terminate an in-progress maintenance transaction or automatically retry it.

Repair restores the owned COM activation, sign-in registration, namespace
provider registration and fixed WinFsp startup capability. It preserves VM
approvals. A pending uninstall must be completed before reinstalling host
support; repair does not erase its journal.

Uninstall records each protected mapping in a root-protected maintenance
journal before withdrawing discovery. It verifies the profile's fixed command,
owner, installed image, managed identity, account and instance. As SYSTEM it
requests normal unmount through the existing protected stop/completion events.
Busy handles and timeouts retain the journal; they do not trigger a launcher
kill, forced unmount, event-ACL change or VM shutdown. Profile retirement follows
normal idle checks. Incomplete journal entries are never treated as authority
to stop an unrelated instance.

Unmapped hosted pairs left by an interrupted provisioning flow are inspected
through their protected fixed profile records. Their complete command must match
the installed production runtime, images, managed identity and account. Actual
instance tuples returned by the official WinFsp Launch inventory can receive the
same normal stop request. Absence from a possibly truncated inventory is never
an idle proof. The separate conservative idle check must still pass before
retirement; unknown installation provenance remains pending.

The fixed WinFsp startup capability is removed only after hosted profiles have
retired. Grants and removals share a protected global mutex with a short wait.
The mutex's owner and complete DACL are verified before use, so an ordinary
process cannot substitute its own pre-created lock. Maintenance reads the
current SCM/WinFsp filesystem-driver DACL and removes only an exact fixed
capability SID, exact owned access mask, ordinary allow ACE and zero ACE flags.
Other entries remain byte-for-byte; unexpected masks and deny entries are
retained and reported. This is never restoration of an installation-time DACL.
Installed and historical WinFsp service identities are enumerated through SCM,
validated as filesystem drivers and changed without stopping/deleting drivers.

After successful profile and policy cleanup, removal unregisters owned COM,
sign-in and namespace-provider entries. The runtime service, VM approvals, VM
data and installed binaries remain. Explorer or an existing session may retain
loaded binaries until sign-out; removal does not recursively erase the protected
installation folder. A later ordinary installation/provisioning flow can restore
host support using the retained approvals.

The source implementation requires separate compilation, authentication-negative
tests and owned synthetic lifecycle fixtures. A source-level interface or ACL
fixture is not proof of a complete real mount/unmount or cross-session flow.

References: [RPC call attributes](https://learn.microsoft.com/en-us/windows/win32/api/rpcasync/ns-rpcasync-rpc_call_attributes_v2_w),
[RPC impersonation](https://learn.microsoft.com/en-us/windows/win32/api/rpcdce/nf-rpcdce-rpcimpersonateclient),
[service enumeration](https://learn.microsoft.com/en-us/windows/win32/api/winsvc/nf-winsvc-enumservicesstatusexw),
[security-information updates](https://learn.microsoft.com/en-us/windows/win32/api/aclapi/nf-aclapi-setsecurityinfo).
## Recoverable installation publication

Installation does not require transactional registry support. It verifies and
pins the complete content-addressed host package, then writes and flushes a
bounded `PendingGuestFilesystemInstall` intent under the protected product key.
The intent identifies one exact candidate package and the fixed external
registration keys that were absent before the operation. Existing foreign keys
are retained; recovery cannot adopt arbitrary keys or execute a caller-selected
program.

The installer serializes writers, publishes the owned COM, sign-in and provider
entries idempotently, and verifies the resulting discovery records. It flushes
the affected hives before writing and flushing one complete `ActiveInstallation`
value as the logical commit record. It clears and flushes the pending intent
last. These steps provide recoverable publication, not a physical transaction
across the SOFTWARE and SYSTEM hives.

New consumers refuse pending, changing or uninstalling installations. The
session agent also checks that its image belongs to the active package. Normal
Repair revalidates the complete candidate package and resumes the pending
publication. An interrupted operation can temporarily leave support unavailable;
do not remove its intent or edit individual registration values to force it
active. Existing legacy metadata is retained for compatibility, and an already
running older desktop agent may require sign-out before it is replaced.

Uninstall keeps a flushed root-level `Uninstalling` gate until the installation
root is removed, including the final interval after deleting its child journal.
Repair does not bypass that gate. These source-level recovery paths require
separate installed-package and interruption acceptance; a clean build does not
prove power-loss recovery.

## Pending installation inspection and recovery

The typed maintenance operations `InspectInstall`, `RecoverInstall`, and
`AbortInstall` accept no paths, registry names, account identifiers, or package
selection. Their fixed CLI actions are `--guest-files-inspect-install`,
`--guest-files-recover-install`, and `--guest-files-abort-install`. They use the
existing authenticated administrative service transport and pinned pending
candidate package. The original maintenance interface and endpoint remain unchanged for Repair
and Uninstall. Installation recovery uses a separate interface and endpoint;
older clients continue to use their original wire contract. A service update is
required before new recovery actions can use the new interface.

Inspection is read-only. Its typed result includes `PendingInstall`, `CanAbort`,
fixed diagnostic codes and eight logical target proofs: Installation, COMClass,
COMLocalServer, COMAppID, SignInRun, ProviderService, NetworkProvider and
ProviderOrder. `ExactCandidate` and `ExactPrevious` refer only to an exact
sign-in command match. `OwnedMarkerOnly` is weaker than complete ownership
proof. `ForeignValueRetained`, `ForeignOrUnmarkedRetained`,
`UnexpectedChildRetained` and `MalformedValueRetained` identify retained evidence.
No raw registry values, local installation paths or account data are returned.
The native and RPC outputs retain the same bounded diagnostic vocabulary.

Version 1 journals have no before-image. They report `MissingRecoveryBaseline`;
abort cannot invent original COM permissions, provider order or active
installation from a previous agent name. Deleting PendingGuestFilesystemInstall
is not repair. When a foreign Run value or provider child blocks an old pending
operation, preserve both it and the pending journal. Review these exact protected
locations read-only to establish which component owns the collision:

| Logical target | Protected registry location or value |
| --- | --- |
| Installation | `HKLM\SOFTWARE\NanaBox\GuestFilesystemHost`, `ActiveInstallation` |
| COMClass / COMLocalServer | The fixed GuestFS CLSID under `HKLM\SOFTWARE\Classes\CLSID` and its `LocalServer32` child |
| COMAppID | The same fixed GUID under `HKLM\SOFTWARE\Classes\AppID` |
| SignInRun | `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run`, `NanaBoxGuestFilesystemSession` |
| ProviderService | `HKLM\SYSTEM\CurrentControlSet\Services\NanaBox.GuestFilesystem.Namespace` |
| NetworkProvider | The provider service's `NetworkProvider` child |
| ProviderOrder | `HKLM\SYSTEM\CurrentControlSet\Control\NetworkProvider\Order`, `ProviderOrder` |

Use the owning component's maintenance workflow to resolve a proven collision
before retrying `RecoverInstall`. If ownership cannot be established, leave
support unavailable and retain the journal. Recover replays only the protected,
manifest-verified candidate and preserves foreign registrations; it cannot
bypass a collision or make an old unrecorded baseline recoverable.

Version 2 intents durably capture raw before-images of allowlisted values,
existing child/value names, the old complete active installation, and Prepared,
COMWritten, DiscoveryWritten, ProviderWritten and Committed checkpoints. These
are fixed-value snapshots, not complete registry branch backups. Shared Run and
ProviderOrder keys are never removed. Newly created owned keys are removed only
when they are leaves with no unknown values or children. Before every target
restore, current state must equal the protected after-image or already equal
its baseline. The writer rechecks before each value write. An Aborting
checkpoint permits continuation after recorded partial rollback.

A crash between a write and its next durable checkpoint remains indeterminate.
Abort retains the journal in this window; forward recovery may converge the
candidate and establish a new checkpoint. Unrecognized state, changed children,
unknown values and foreign replacements are retained. Abort pins the old
package when recorded, restores only the fixed transaction registrations and
clears the intent only after re-reading and verifying the complete fixed-value
baseline. It retains installed files, guest approvals, runtime service, mounts
and unrelated startup capability policy. No VM shutdown or forced unmount is
part of installation recovery.

The settings page exposes protected-registry inspection as an explicitly
advisory read-only view, with a pending-intent stability check. It does not
request elevation for this read. Authoritative mutation repeats all proof under
the service writer lock. Recovery and abort use localized confirmations and
show completion status; a subsequent Inspect supplies detailed baseline and
ownership diagnostics. The fixed CLI actions return the typed service result.


The two administrative transports are explicitly separate:

| Contract | Local endpoint | Interface / reply | Operations |
| --- | --- | --- | --- |
| Existing maintenance | `NanaBox.GuestFilesystem.Maintenance.v1` | `NanaBoxGuestMaintenanceRpc` v1.0, `NBGFM_REPLY` Version 1 | Repair=1, Uninstall=2 |
| Installation recovery | `NanaBox.GuestFilesystem.InstallRecovery.v2` | `NanaBoxGuestInstallRecoveryRpc` v2.0, `NBGFR_REPLY` Version 2 | InspectInstall=3, RecoverInstall=4, AbortInstall=5 |

The service registers both authenticated interfaces. Each has its own generated
IDL header/stubs and fixed endpoint. The new reply carries bounded typed flags,
diagnostic bits and eight proof enums; the original reply layout is unchanged.
Both use the same elevated-caller, exact protected-image and SYSTEM-service
identity checks.

A version 1 pending candidate may be an immutable older executable that does
not recognize new CLI flags. Recovery launches it with the original
`--guest-files-repair-support` action so its existing v1 client can reach the
preserved v1 service interface. An abort request for that old journal returns
read-only missing-baseline diagnostics before launching it. A newer frontend
routes through the selected protected host rather than weakening the RPC caller
image pin. Read-only inspection remains available even when the old candidate
cannot execute.
