# Windows guest filesystem namespace

This component implements the Microsoft Network Provider (NP) API for Explorer
browsing of `\\vm$\`. It does not replace WinFsp, the existing hosted bootstrap,
the protected runtime inventory, or the guest filesystem protocol. Windows guest
drive roots and the Linux root remain exports of the existing guest server.

## Implementation and deployment gates

`GuestTool/GuestFilesystemNetworkProvider.cpp` implements `NPOpenEnum`,
`NPEnumResource`, `NPCloseEnum`, `NPGetResourceInformation`, and
`NPGetResourceParent`. Global and context enumeration expose a server container
and its currently authorized running VM shares, using the existing authenticated
`GuestFilesystemInventoryRpc::RequestAll` client. Unknown servers are rejected
before service lookup. Only ordinary interactive process identities are accepted;
impersonation, elevated callers, restricted tokens and AppContainers are rejected.
There is no SYSTEM inventory fallback and no credential or logon notification API.

Enumeration handles expire after 30 seconds, with at most 64 outstanding handles
per provider process. Inventory limits and cross-page runtime/service validation
remain enforced by the existing client. A successful browse grants no mount access.

`NPAddConnection`/`NPAddConnection3` support on-demand UNC share connections. They
resolve fresh inventory, select the current account's protected profile mapping,
pin the owned installed frontend, and call the official `FspLaunchStartEx` API.
The existing SYSTEM host must independently validate protected approval and the
current runtime instance. The provider polls the WinFsp driver's
`FspFsctlGetVolumeList` for the exact share prefix for up to 15 seconds, then
rechecks inventory before reporting success. The volume list is bounded to
1 MiB and malformed entries fail closed. Launcher presence or its initialized
event alone is insufficient. Provider callbacks never probe a UNC path or call
WNet/Shell APIs: these can reenter MPR and deadlock its caller. Driver publication
is a readiness observation, not an authorization grant or proof of successful
guest file I/O. Driver calls follow their own timeout behavior; the polling
deadline cannot cancel a stalled driver call.

`NPCancelConnection` requests the existing graceful bootstrap stop. Active-handle
busy refusal remains authoritative. Forced cancellation, alternate credentials,
deferred reconnection and explicit local-drive redirection are unsupported.
The hosted mount may select a free local drive internally. Existing standalone
WinFsp drive-mount functionality remains separate from this provider's UNC API.

The provider passed x64 and ARM64 native builds, export inspection and 30 x64
direct-export checks without MPR registration. The implementation has not yet
passed real MPR /
Explorer browse, provider registration, on-demand ready, busy unmount, service
restart, access revocation and runtime replacement validation gates. Do not infer
these gates from per-share WinFsp tests. MPR must invoke the provider's connection
API when a share is opened; raw filesystem operations do not themselves call
`NPAddConnection`, so direct first-use UNC access without an MPR connection is a
separate integration gate.

## Network type allocation

Microsoft recommends that new providers obtain a network type from Microsoft,
and warns that an incorrect type can make WNet behavior unpredictable.
The builder requires an explicit `-NetworkType` and has no default, sample, SMB
or WinFsp identifier. Use a zero subtype. For isolated integration, an explicitly
selected development candidate can be tested after checking local collisions;
this does not establish global uniqueness or Microsoft allocation. Obtain the
provider's allocated type before distributing a production provider package.
The builder and manifest cannot verify that an allocation exists.

Build with `GuestTool/BuildGuestFilesystemNetworkProvider.ps1`, supplying the
output directory, architecture, assigned network type and optionally the WinFsp
SDK directory. It compiles the existing inventory RPC client and generated MIDL
client stub rather than implementing an RPC wire protocol. The package contains
the native DLL plus a hash/architecture/type manifest. Compiler intermediates are
outside the package. `BuildGuestFilesystemHost.ps1 -NetworkType` includes these
artifacts; omitting the argument leaves `NamespaceProviderIncluded` false.

Run `RegisterGuestFilesystemNamespace.ps1 -Action InstallProvider -ProviderDll
<built-DLL> -PackageManifest <build-manifest>` as administrator. It installs the
native DLL under a protected Program Files directory and publishes the documented
NetworkProvider registry records and provider order. Existing unrelated entries
are retained. Before publication, the installer queries `WNetGetProviderNameW`
for a locally loaded provider claiming the selected type. A different provider
or unexpected query failure is refused. An existing NanaBox provider is accepted
only when its protected ownership marker, provider name and recorded type match.
This check cannot establish global type allocation or find every unloaded
provider. Older NanaBox registrations without the type witness must be removed
with `UninstallProvider` before reinstalling.
An update with the same provider identity installs a new content-addressed DLL
and changes the registered path without overwriting the loaded binary. New
client processes load the new version; an existing Explorer process may keep
using the previous version until it restarts or the user signs out. Changing the
provider name or network type still requires uninstalling the old registration.
No host adapter, virtual switch, bridge, IP
address, route, network service logon or credential is modified.

## Protected profile publication

The hosted mount installer publishes the namespace mapping after its protected
hosted pair is successfully registered, through `-Action PublishProfile -ManagedId
<managed-GUID> -ProfileId <profile-GUID> -UserSid <selected-account-SID>
-RuntimeService <selected-service>`. The hosted installer forwards its `ServiceName`;
the standalone namespace installer defaults to `NanaBox.Runtime`. The namespace
installer checks the owned bootstrap record's VM, account and exact selected
runtime service, and generates a stable per-account mount-instance GUID. It stores
GUID mappings and the validated runtime service under the protected native HKLM
namespace key. Users receive read access and cannot supply an executable, command,
runtime root or service.

Discovery reads only the current account's protected, owner-marked mappings and
queries the authenticated service selected by each mapping. Results are filtered
by both managed VM identity and service. The limit is 256 mappings and eight
services; ambiguous aliases or malformed/incomplete mappings are rejected. The
remaining 30-second browse budget is passed through each selected service and
its RPC pages instead of restarting that budget per service. RPC cancellation
retains its buffers until completion, so cancellation cleanup is not a hard
wall-clock deadline. A
missing service field never falls back to the default service. Previously
published mappings lacking this field require explicit retirement and publication.
Profile and mount-instance identities are rechecked before Launch and during
final discovery revalidation. A published mapping still needs a live runtime and
current server-side approval; publication itself does not grant guest file access.
This installer integration must be enabled by the hosted mount deployment flow;
manual publication is a diagnostic interface, not an authorization UI.

Retirement first calls `-Action RetireProfile -ManagedId <managed-GUID> -UserSid
<selected-account-SID>` to close new profile selection, then uses the existing
hosted profile retirement procedure. Removing a mapping does not stop a running
mount or prove it has stopped. Uninstalling the network provider removes only its
owned provider registration and order entry; it retains protected binaries and
profile mappings for explicit administrative recovery.

## Official API references

- [Microsoft network provider implementation](https://learn.microsoft.com/en-us/windows/win32/secauthn/implementing-a-network-provider)
- [Microsoft NPGetCaps and network types](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npgetcaps)
- [Microsoft NPOpenEnum](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npopenenum)
- [Microsoft NPEnumResource](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npenumresource)
- [Microsoft NPGetResourceInformation](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npgetresourceinformation)
- [Microsoft NPAddConnection3](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-npaddconnection3)
- [WinFsp Launch API](https://github.com/winfsp/winfsp/blob/master/inc/winfsp/launch.h)
- [WinFsp registry records](https://github.com/winfsp/winfsp/blob/master/doc/WinFsp-Registry-Settings.md)

Registry publication creates each new leaf with its protected security descriptor
using `RegCreateKeyExW`; it does not create an inherited key and then apply a
second ACL update. The existing parent is checked first and unexpected concurrent
creation is refused. Existing registrations still require their ownership markers;
an empty key from an interrupted installation is not automatically adopted. See
[Microsoft registry creation security](https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regcreatekeyexw).

Open enumeration handles retain a bounded snapshot, but every share page refreshes
authenticated inventory before returning it. Changed approval, runtime epoch or
protected mapping invalidates that enumeration with a retry result. RPC runs
outside the provider handle lock; concurrent use of the same cursor is rejected
instead of advancing it twice. This narrows discovery staleness; file access still
requires the independent live broker lease.

Connection failures use the documented provider-side `WNetSetLastErrorW` API and
return `ERROR_EXTENDED_ERROR` for stage-specific failures. Callers can immediately
use `WNetGetLastErrorW` on the same thread to obtain the fixed stage and original
Win32/NTSTATUS code. Descriptions contain no guest command, password or guest file
contents. This diagnostic API stores error context; it does not browse a UNC path
or initiate another provider request. See [provider error reporting](https://learn.microsoft.com/en-us/windows/win32/api/npapi/nf-npapi-wnetsetlasterrorw).

New provider packages are installed in immutable SHA-256 subdirectories. An owned,
protected package witness and the matching binary hash allow reinstalling retained
packages after unregistering the provider. Existing files without that witness
remain refused. Old modules and package directories are retained; installation
never overwrites a DLL that another desktop process may still have loaded. A fresh
process can validate a new registration, while an existing Explorer cache remains
a separate refresh consideration.

The provider shares the desktop session's registered WinFsp library resolver. It
accepts the official `bin` junction only through the restricted in-installation
`SxS/sxs.<identity>/bin` layout, obtains the final target from the opened image,
and applies the existing strict ownership/no-reparse checks to that target and
its ancestors. It loads and compares the canonical pinned path; arbitrary
junction targets and targets outside the registered installation remain refused.
