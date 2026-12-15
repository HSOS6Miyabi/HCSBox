# Native HCS migration storage contract investigation

Status: research, not an implemented storage consistency provider. This document
does not authorize enabling the forward migration gate. No host, HCS, VM,
network, certificate or ACL operations were performed for this investigation.

## Implemented VHD mirror foundation

`NanaBox/HcsMigrationStorageMirror.h` implements a real Windows VHD/VHDX mirror
session and a replaceable backend/operation boundary for host-free mock checks.
Its typed Admit, Start, Cancel and Break requests require the bound session,
source runtime, operation, expected revision/phase and confirmation. An internal
owner callback verifies retained broker authority; the confirmation field is
not ownership evidence. A caller-supplied protected journal publisher must
durably flush each intent before native mutation.

Admission pins the source local file identity and protected ancestors, opens a
version-2 virtual disk handle, and claims a fresh protected operation directory
with CreateDirectory (existing directories fail). Mirror uses only native flag
NONE and never adopts a pre-existing target. Disk-space preflight is not a
reservation; partial output and the journal remain after failure. Explicit
Cancel/Break requests require native completion observation before becoming
Cancelled/Broken. Break freshly rechecks synchronization before submission.
Disconnect/destruction does not cancel, switch, delete or reopen by name.
In-flight disk/event handles and the stable heap OVERLAPPED remain retained.
The process registry's explicit `InspectRetained` can observe orphan operations
and release resources only after native terminal completion; it cannot cancel,
break, resume a session or establish a durable handoff. Unsettled mirrors keep
mirroring until an explicitly authorized native outcome; there is no automatic
orphan cancellation. A journal failure permits native observation while leaving
durable phase evidence uncertain. Cancellation racing with native success is
reported as UncertainOutcome, not proof that the source backing remains active.

This foundation operates on one VHD chain's mirror operation. It is not wired
into source/target HCS admission, does not replicate VMGS/runtime files, and
always reports VM-wide consistency and forward eligibility as false. Its local
source identity is explicitly scoped to one host. The new target directory is
broker scratch admission, not a global shared-backing identity proof.

## VM-wide local preparation and recovery

Live-source `Plan` and `Inspect` now include a read-only `SourceStorage`
diagnostic. An identified namespaced owner's configured virtual-disk topology
is normalized by native SCSI controller and LUN. The probe pins ordinary local
files and their ancestors, observes each VHD/VHDX backing chain through
information-only native handles, and binds the distinct configuration, VMGS and
runtime-state files by local identity and creation time. It checks the exact
currently persisted configuration before and after inspection. The report exposes
slots, counts, virtual capacity, or a non-path failure status, not local file
identities or paths. It is not an HCS-held attachment readback or a final cut.
Temporary Guest Tool media, other optical/raw storage, VirtualPMem, unmanaged
or changed configuration, and absent persistent state block this diagnostic
or make it unavailable rather than silently dropping a dependency.

The broker-only local preparation implementation binds the exact source and
enrolled peer/session to the complete expected slot set. Each registered
single-disk native mirror has its own operation GUID, phase and revision.
Current broker admission accepts only base VHD/VHDX disks; differencing chains
are inventoried but not admitted to group preparation. Every member must be
admitted before the first mirror can start; Break is unavailable here. The
protected aggregate receipt is updated by compare-and-swap with flushed
readback. Existing journals, stale/unknown members or ambiguous writes are
never replayed. A new broker process can validate a receipt against the exact
previously enrolled plan and operation set, but can only report the last
durable phases. It cannot resume a lost native handle or infer a writer.

Group preparation has no management command enabled. VMGS and runtime-state
are explicitly **not captured**, synchronized disks do not establish a shared
final cut, and both source and destination forward gates remain unchanged.
The portable fixture injects journal/CAS failures and verifies exact-set
matching; the native mirror and receipt writer still need isolated Windows
integration and two-host storage/failure acceptance.

## Public native evidence

The local Windows SDK 10.0.26100.0 `um/computecore.h` declares source initialize,
source start, transfer and finalize with an HCS system, asynchronous operation
and options document. The public
[Microsoft migration schema](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/migration.go)
describes TCP memory transport, source/destination roles and Stop/Resume
finalization. It provides no storage identity, disk replica final-cut or
storage writer handoff option.

The [Microsoft migration controller](https://github.com/microsoft/hcsshim/blob/main/internal/controller/migration/controller.go)
starts the destination before memory transfer (`runTransfer`, lines 225-249).
Its finalize path handles the compute-system outcome and subsequent resume.
These operations do not establish that writable backing files can safely be
opened by two hosts or that a replica is current.

The [public HCS configuration schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#attachment)
lists SCSI attachments and their paths, read-only and caching settings. It
does not document a deferred writer-open or migration storage fencing setting.
Its GuestState section defines VMGS and runtime paths as persistent backing;
ForceTransientState instead uses files as templates for transient state.
Substituting transient templates changes persistence semantics and is not a
storage handoff proof.

Absence from these published contracts does not prove the platform cannot
perform storage handoff. It means this implementation currently has no public
contract sufficient to rely on such behavior. Successful creation/start in one
experiment alone would not establish safe fencing or failure recovery.

## Real replication primitive, with remaining limits

The SDK `um/virtdisk.h` contains `MirrorVirtualDisk`,
`GetVirtualDiskOperationProgress` and `BreakMirrorVirtualDisk`. The
[MirrorVirtualDisk contract](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-mirrorvirtualdisk)
describes continuing mirroring and write duplication after synchronization.
Cancellation leaves the original active; breaking the mirror activates the
mirror. This is a genuine candidate for VHD replication, unlike file pre-copy.

The [Microsoft sample](https://github.com/microsoft/Windows-classic-samples/blob/main/Samples/Hyper-V/Storage/cpp/MirrorVirtualDisk.cpp)
uses `OpenVirtualDisk` version 2 with access NONE. It observes asynchronous
progress before switching to the mirror. A production owner must retain the
native disk handle, event and OVERLAPPED for the entire operation and durably
journal intent before switching or canceling.

That primitive alone leaves unresolved the HCS-held active disk's manipulation
contract, the destination opening the mirror while mirroring remains active,
destination cached metadata, multi-disk cutover, persistent VMGS/runtime state,
and restart/recovery after an ambiguous switch. The SDK's live-migration mirror
flag name alone is not a documented solution to these questions.

## Required shared-backend contract

A shared-storage implementation needs authenticated storage-service authority,
not an administrative assertion that two paths are equivalent. Admission must
bind the exact source epoch/session and destination to the same backing objects
for every SCSI attachment and complete differencing parent chain, ISO, VMGS,
runtime state and any other persistent dependency. Namespace aliases, copied
VHD identifiers and a local volume/file ID cannot by themselves establish a
common backend across hosts.

[Microsoft documents VHD identifiers as surviving file copies](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-get_virtual_disk_info_version).
[SMB resume keys identify an open](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-smb2/594abdf9-c122-4951-aba9-577b714674c4),
so independently obtained keys are not a permanent shared-object identity
comparison scheme.

The backend must additionally provide a documented way for the destination to
prepare and receive memory without competing for the source writer, followed
by an atomic, durable and independently verifiable writer handoff. A lock in a
broker sidecar file does not fence HCS disk handles. Loss of either broker or a
timeout must preserve fencing; recovery cannot infer ownership from a missing
connection or reconstruct permission from a VM name.

## Next implementation decision

Before implementing a provider, obtain either a Microsoft-supported shared
VHD/VMGS migration writer contract, or a concrete external storage backend with
documented identity, final-cut and HCS writer fencing APIs. Then implement the
provider with retained native evidence and bind it to both source and target
admission and commit, including durable recovery. An abstract interface,
inventory collector or standalone VHD mirror wrapper is useful preparatory
work, but none completes migration storage consistency or justifies returning
`StorageConsistencyVerified: true`.

The existing forward gate must remain until that implementation and its
failure/recovery validation exist. Diskless or permanently local-only
restrictions are not substitutes for the requested storage-backed migration.
