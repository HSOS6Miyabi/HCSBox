# Native HCS destination agent and enrollment

Implementation record, 2026-12-01. No migration, network connection, HCS call,
VM operation, certificate installation, ACL modification, build, or test was
executed by this implementation task. Platform compatibility remains unverified.

## Storage correctness gate

Forward destination migration is currently disabled independently of source-side
checks. HCS memory transfer does not replicate ongoing virtual-disk writes.
Local disk pre-copy, file IDs, private ACLs, and administrator enrollment prove
local admission; they do not prove that source and destination observe the same
final storage cut. No real shared-storage or replication final-cut provider is
installed in this target implementation.

Create, Start, transfer authorization, Transfer, Commit, Finalize, and Resume
therefore return ERROR_NOT_SUPPORTED before their state-changing paths. Create
cannot admit a new destination system, and even an authenticated source-stop
receipt cannot release a destination into execution. Target Inspect reports
StorageConsistencyVerified false. Inspect and explicit Fence remain available
so an already-started session can be observed and safely fenced for recovery.
There is no administrator boolean or enrollment metadata override.

The lifecycle below records implemented code behind this gate. It is not an
enabled or completed cross-host migration feature. Integrating a real provider
with independent destination verification and a source-bound final cut remains
required work; adding this gate does not complete that work.

## Native destination contract

The implementation follows Microsoft's [VM schema](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/virtual_machine.go),
[migration schema](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/migration.go),
[native start implementation](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/v2/migration.go),
and [two-sided controller](https://github.com/microsoft/hcsshim/blob/main/internal/controller/migration/controller.go).
Destination creation embeds `VirtualMachine.MigrationOptions` with origin
Destination and TCP memory transport. Destination start calls
`HcsStartComputeSystem` with `DestinationMigrationOptions.NetworkSettings.SessionId`
and attaches the retained, real local TCP socket at
`hcs:/VirtualMachine/LiveMigrationSocket` using `HcsResourceTypeSocket`.
The destination independently submits transfer with origin Destination.
After authenticated source-stop proof it finalizes with Resume, then calls
`HcsResumeComputeSystem`. Only a successful
resume operation followed by Running properties from the retained scoped HCS
handle establishes destination-running evidence.

Source/destination starts may overlap. Destination-start acknowledgement means
the native start was submitted successfully and its operation/socket remain
retained; completion is polled independently. Destination transfer completion
requires successful native operation completion. A worker progresses the target
while source native transfer is pending; management polling does not drive the
memory transfer. Prepare explicitly authorizes Create, Start, and transfer.
Inspect issues no native state-changing operation. Native acceptance and
completion remain separate.

Destination Resume requires a distinct authenticated Commit receipt bound to the
complete enrolled session. Only the source runtime owner emits it, through the
explicit CommitTarget action, after source Stop finalize completed and a fresh
exact-handle source-exit observation succeeded. The target flushes this proof
before any finalize/resume submission. A missing receipt, uncertain source stop,
or disconnect never authorizes target execution. Target running acknowledgement
therefore follows source stop, and cannot be used to authorize source stop.

## Explicit provisioning

Administrators independently provision `migration-peer-{TargetId}.json` under
the existing protected HCS administrative store on both hosts. This file is not
accepted from guest JSON or runtime management requests. Its closed fields are:

* Version: 1.
* Role: Source on the source host, Destination on the destination host.
* Binding: SessionId, SourceRuntimeId, SourceNamespaceId, SourceKernelId,
  TargetId, TargetNamespaceId, TargetKernelId, NativeSessionId (nonzero uint32).
* LocalCertificateSha256 and RemoteCertificateSha256: distinct lowercase
  64-character SHA-256 pins for the already provisioned identities.
* ConfigurationPath: an explicitly managed, protected local configuration.
* DiskBindings: local Path and BackingIdentity entries for every referenced disk
  or VM state file. Paths must resolve to distinct local files.

Both hosts must provision the same complete Binding. Each host's local pin is
the other's remote pin. The target must use its independently managed
destination configuration and local storage bindings, not a source-supplied
HCS document. The source record does not grant permission to create files on the
target. No certificate issuance, installation, private-key export, or ACL repair
is performed. See [transport details](HcsMigrationTransport.md).

Administrators also provision `migration-endpoint-{TargetId}.json` with Version
1, TargetId, Address, ControlPort, MemoryPort in that protected store. The source
Address selects the remote host; the target Address is a numeric local interface
for the listener. Distinct nonzero ports are required. An address identifies an
endpoint; mutual TLS, certificate pins, endpoint roles, and the full binding
authenticate it. Two separate TLS channels carry control and memory traffic.
Control is established before Memory. No unencrypted remote TCP socket is given
to HCS; HCS receives a local endpoint of the authenticated memory bridge.

After authentication and exact binding exchange, each host atomically creates
and flushes a separate one-use Control/Memory claim. An existing claim prevents
replay, including after process restart. A failure burns that enrolled session;
there is no automatic claim deletion or replacement. A subsequent session needs
explicit independent administrative provisioning with a new session identity.

## Admission and owner integration

`ConnectEnrolledTarget(TargetId)` creates the concrete `EnrolledTargetLease`.
Before installing it, the serialized runtime owner must compare its immutable
Binding with the current source namespace, kernel identity, runtime epoch,
requested session and target. The runtime retains this lease; guest requests
cannot construct one or inject authentication booleans, sockets, or handles.
Plan/Inspect of an unenrolled runtime must remain local and side-effect free.

`ServeEnrolledTarget(TargetId)` runs the destination endpoint using both enrolled
identities and local configuration. It must execute as an explicitly requested
administrative service/command. The first Create request admits the protected
configuration, pins ancestor/file identities, acquires artifact references, and
publishes destination intent before creating the HCS system. After intent, the
runtime grants only the exact target VM identity access to the already admitted
files using `HcsGrantVmAccess`, following the existing VM owner path. It never
resets their ACLs or grants VM-group access. Guest/runtime state paths must both
be explicitly provisioned and admitted; the agent creates no implicit state file.
The initial supported
profile excludes external networking, shares, GPU assignment, named-pipe consoles,
guest filesystem access, raw extra HCS settings, and saved-memory restore. These
features require separate destination resource admission before being enabled.
The reference lease starts in Runtime role with an unbound epoch, then binds the
observed destination epoch before Created is published. Namespace and kernel
identity are checked by the existing registry; no registry gate is relaxed.
Existing local fixed-volume storage admission is insufficient to enable this
workflow. This agent does not copy disks or establish storage replication, so
the independent storage gate above continues to block all forward operations.

The target never reopens a VM by name after losing its retained operation or
handle. An existing target journal prevents replay after owner loss. Pending,
intent, or uncertain state never establishes success. A failed or disconnected
session retains HCS/socket/storage lifetimes and durable evidence; it never
implicitly resumes or deletes a VM. Explicit fencing submits target termination,
waits for native completion, and requires a fresh exact-handle exit observation before source
recovery. Missing or ambiguous evidence fails closed.

## Verification ledger

The SDK/native options were reconciled against the linked Microsoft sources.
Source review is separate from compilation and live execution. Real mTLS
handshakes, second-host storage preparation, processor/device compatibility,
destination start, transfer, resume, running acknowledgement, fencing, and
source finalization have not been demonstrated by this task. No accepted RPC,
export-presence flag, journal record, or interface design is a successful
cross-host migration result.
