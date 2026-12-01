# Retained disconnected adapters

Each network adapter offers **Keep an isolated device when disconnected**.
The default remains the existing remove/add behavior for older configurations.
When enabled, disconnecting keeps a device attached to an individually owned
HCN private network. It has no physical uplink, host port, DHCP or peer endpoint.
The guest link can still appear up; this mode provides traffic isolation rather
than claiming native cable-state control. Native HCS `ConnectionState` updates
require schema 2.4 and are a distinct mechanism.

Reconnecting restores the selected network and previously assigned MAC address.
The compatibility path replaces the HCS attachment when moving between networks;
the guest can briefly observe device removal and rediscovery during that change.
The logical connection state and actual device presence are separately reported
by runtime control (`Connected` and `DevicePresent`). Reserved isolation networks
cannot be selected as ordinary connected networks in NanaBox.
`NetworkId` selects an HCN network ID. An associated VMMS virtual switch can
have a different ID; importing its switch ID does not identify the HCN network.
Reload also checks observed device presence and policy verification before
reusing an unchanged configuration, so a failed attachment can be retried even
when the adapter's logical state remains disconnected.

Live attachment with explicit port policies uses the native schema-2.4
`ConnectionState`: create the device disabled, apply the policies, then enable
the connection. The active compute document must already use schema 2.4 or
later on a supporting host. Older schemas reject this connection before any
device mutation and require applying it while stopped. They still support
retained isolated devices at startup. The implementation does not pause a VM
to remove/add its NICs; HCS can reject those device operations while paused.
The connection menu explains the stopped-application requirement and disables
the unsupported live-connect action. Native 2.4 admission needs a compatible
host for integration testing; a host advertising only 2.3 cannot establish it.

The optional Boolean `RetainDisconnectedDevice` requires configuration version 7.
Version 7 also retains an explicit `HcsIdentity`: `null` for a global VM or the
existing namespace/kernel identity object for a scoped VM. Removing this
discriminator fails closed. Older readers reject version 7 instead of silently
dropping the retention policy.

Private network IDs are recorded before creation in an Administrators/SYSTEM
store named `NanaBox.DisconnectedAdapters`. New stores prefer ProgramData. If
its ancestors permit untrusted replacement, NanaBox instead creates its own
private directory under the protected Program Files known folder. It never
repairs parent permissions. An existing store always retains its location and
must pass the same checks; finding both locations refuses automatic selection.
Existing network names do not grant ownership. Records
are checked against the requested adapter, VM owner, network ID, private type and
name. Reuse requires the network to be empty. Private networks persist across
stops, preserving their identity for saved state and checkpoint continuation;
ordinary endpoint cleanup does not reclaim them automatically.

Creation snapshots host IPv4/IPv6 protocol bindings by adapter GUID. A hidden
recovery watchdog must start before HCN is called. The caller restores changed
bindings in its completion/failure path; the watchdog retries if completion is
not signalled. Originally disabled bindings remain disabled. No physical adapter
or external switch is selected or rebound by this operation.

NanaBox serializes host network mutations across its administrative processes
with a protected machine-wide mutex. A concurrent operation reports busy rather
than restoring a protocol snapshot over another NanaBox network change.

Runtime testing must establish actual guest device presence, private network
isolation and MAC retention. Configuration serialization alone does not prove
these properties.

References: [Microsoft HCS schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#networkadapter),
[Microsoft HCN network types](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnnetwork.go).

On the tested HCS 2.3 host, a cold start with four adapters succeeded and the
retained device was visible in the guest. A live retained-adapter toggle with
explicit port settings did not: Pause/restore returned `0xC0370103`, and HCS
Remove returned `0xC0370105` before any Add. The device remained present but
disconnected. Until the live path supports this HCS version, apply explicit
port-setting changes while the VM is stopped; the live reconnect gate remains
open.

Live policy admission also requires a successful HCS Basic service-properties
report containing a supported 2.x schema at least 2.4. NanaBox limits the usable
admission version to both this report and the document used to create the active
VM. Missing, malformed or failed capability discovery grants no live admission;
a configuration requesting a newer schema alone is insufficient. Runtime status
reports `ActiveHcsSchemaMinor` and the separate `NetworkAdmissionSchemaMinor`.