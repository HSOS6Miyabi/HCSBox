# Owned overlay volume leases

Overlay leases combine read-only container antecedents with a mounted, formatted
managed scratch VHDX. They are separate from directory storage-filter leases and
container runtime storage. The manager opens only catalog-owned `scratch.vhdx`
files, verifies their directory and file identities, and mounts a previously
unloaded disk without assigning a drive letter. Existing mounted volumes,
physical disks, VM disks, caller paths and caller native handles cannot enroll.

Open **Container storage layers → Overlay volume leases…** for the independent
overlay dialog. Creation selects a ready scratch disk, ordered read-only
antecedents, `WCIFS` or `UnionFS`, and a consumer UUID. The scratch disk must
already have passed managed formatting. The UI shows the complete selected lease
record, including all owners, native stage and recovery operation UUID. Release
and recovery preselect a recorded owner; acquiring an additional owner uses the
editable UUID. The native CLI uses the same dispatcher.

## Request protocol

`HcsLayerOverlayList` with `Version: 1` returns `Overlays`, `Disks` and `Catalog`.
Use their current revisions for creation:

```json
{
  "Version": 1,
  "Action": "HcsLayerCreateOverlayLease",
  "DiskId": "11111111-1111-4111-8111-111111111111",
  "Parents": ["22222222-2222-4222-8222-222222222222"],
  "FilterType": "WCIFS",
  "ConsumerId": "33333333-3333-4333-8333-333333333333",
  "ExpectedRevision": 0,
  "ExpectedDiskRevision": 4,
  "ExpectedLayerRevision": 2
}
```

The response includes the new `LeaseId`, `OperationId`, `JournalId` and current
catalog snapshots. A consumer UUID is a logical administrative owner, not a
credential or process ID. Keep it to release its reference. The first reference
owns the mount. Further distinct references retain the same immutable disk,
antecedent order and filter type without another native attachment.

`HcsLayerAcquireOverlayLease` and `HcsLayerReleaseOverlayLease` require `Version`,
`Id` (the overlay lease ID), `ConsumerId`, and current overlay `ExpectedRevision`.
Acquisition by an existing owner does not duplicate its reference. A foreign
release fails. Releasing a nonfinal owner changes only references. Releasing the
final owner detaches the overlay first and then the owned virtual disk. It never
deletes the disk, its directory or layer data.

Recovery is explicit:

```json
{
  "Version": 1,
  "Action": "HcsLayerRecoverOverlayLease",
  "Id": "44444444-4444-4444-8444-444444444444",
  "ConsumerId": "33333333-3333-4333-8333-333333333333",
  "ExpectedRevision": 6,
  "ExpectedOperationId": "55555555-5555-4555-8555-555555555555",
  "Confirmed": true
}
```

Only the remaining owner of a Pending or Uncertain native operation qualifies.
The exact observed operation UUID and current revision are required. Recovery
allocates a new operation UUID and journal; it never reattaches a disk or retries
overlay attachment. Failed detach preserves the owner and all resource holds.
If the exact owned disk handle reports unloaded, recovery can record Released
without mounting it again. A normal last-owner release encountering an unloaded
disk records Uncertain first, requiring the explicit recovery choice.

## Durable ownership and failure handling

`overlays.json` is the revisioned authority for both disk and antecedent holds.
All operations share the storage store's exclusive process-held lock. The lease
reservation is published before native disk attachment. Every non-Released
lease, including Pending and Uncertain, blocks scratch formatting, deletion and
discard, and antecedent export/destruction through the product dispatcher.
Read-only antecedents may still be shared with containers. The reservation and
all resource holds live in one ledger, avoiding a partial cross-catalog reference
acquisition. A corrupt or unrecognized ledger refuses mutation admission.

Native progress publishes these stages before proceeding:

1. Reserved → MountIntent → Mounted.
2. AttachIntent → Attached (Ready).
3. DetachIntent → OverlayDetached → DiskDetachIntent → Detached (Released).

The mount uses `NO_DRIVE_LETTER | PERMANENT_LIFETIME`. Closing the command process
does not release it. An explicit last-owner release or recovery is necessary.
The implementation enables volume management privileges on a private scoped
thread token and restores the caller's prior token, without adjusting the
process-wide token.

The mount path comes only from `HcsGetLayerVhdMountPath` on the identity-pinned
owned VHD handle. Mounted stages require a canonical volume GUID path and the
observed volume-root file identity. Every later overlay native operation checks
both again and retains a root pin. Directory and VHD pins permit native writes
while preventing replacement. Before any overlay call was possible, a failed
mount may have only MountIntent evidence; recovery can detach that exact VHD
handle while retaining MountIntent until unloaded is observed. Reserved with an
unexpected loaded disk is refused because no owned mount intent exists.

Each request has a protected `overlay.<UUID>.json` journal with its original
record, requested owner, operation identity, stage revisions and failure result.
The original failed journal survives recovery. Publication failure can leave the
last durable record Pending or Uncertain even after a native call returned.
Refresh all catalogs after an error or missing report. Native HRESULT failure
never triggers automatic cleanup, forced detach, retry, guessed success or
recursive deletion. Successful release still requires observed disk absence.

The source implementation has not been exercised with actual native mounts,
overlay operations or UI interaction. Neither API export availability nor a
catalog-only test establishes support on the Windows 10 development host. The
host's filter type, antecedent format and writable volume layout must support
the chosen overlay. Unsupported requests may leave an explicitly recoverable
owned attachment. Legacy writable mount/export workflows remain separate work.

## Official API references

- Microsoft's [hcsshim overlay attach adapter](https://github.com/microsoft/hcsshim/blob/main/computestorage/attach.go)
  describes overlay attachment to a mounted writable volume with read-only
  antecedents and a filter selector.
- Its [overlay detach adapter](https://github.com/microsoft/hcsshim/blob/main/computestorage/detach.go)
  constructs detach options containing the filter selector, separately from
  directory storage-filter detachment.
- Microsoft's [filesystem filter selectors](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/layer.go)
  define `WCIFS` and `UnionFS`. The Windows SDK `computestorage.h` declares
  `HcsAttachOverlayFilter` and `HcsDetachOverlayFilter` with a volume mount point
  and layer-data JSON. No working Microsoft Learn overlay-specific page was
  available during implementation; the SDK and Microsoft's own adapter are the
  primary contract references.
- [AttachVirtualDisk](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-attachvirtualdisk)
  documents access rights, privilege requirements and mounted-disk rejection.
- [Virtual disk attachment flags](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-attach_virtual_disk_flag)
  describe suppressing drive letters and retaining the attachment beyond handle
  lifetime.
