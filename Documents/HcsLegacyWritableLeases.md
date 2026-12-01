# Owned legacy writable mount leases

Legacy writable layers use two native locations: the mounted writable filesystem
and a separate legacy registry-hive directory. The owned legacy workflow now
initializes and exports this format. It does not attach an overlay filter or a
directory storage filter, and does not register a container runtime.

Open **Container storage layers → Owned volume workflows… → Legacy writable
mounts**. The separate legacy dialog provides initialization, additional owner
references, export, release and explicit recovery. The neighboring overlay
workflow remains a distinct choice.

## Initialization and ownership

Start with a managed scratch VHDX that has already passed formatting and is
Ready, unreferenced and unloaded. Initialization requires explicit confirmation
because the selected scratch filesystem receives native writable-layer data.
Neither an existing mounted volume nor an external file can enroll. Choose one
or more ready read-only antecedents in their existing catalog order and retain
the consumer UUID used to identify the administrative lease owner.

`HcsLayerLegacyLeaseList` with `Version: 1` returns `Legacy`, `Disks`, `Catalog`
and `Overlays` snapshots. Initialization uses their current revisions:

```json
{
  "Version": 1,
  "Action": "HcsLayerInitializeLegacyWritable",
  "DiskId": "11111111-1111-4111-8111-111111111111",
  "Parents": ["22222222-2222-4222-8222-222222222222"],
  "ConsumerId": "33333333-3333-4333-8333-333333333333",
  "ExpectedRevision": 0,
  "ExpectedDiskRevision": 4,
  "ExpectedLayerRevision": 2,
  "Confirmed": true
}
```

The shared native CLI dispatcher supports these requests through
`NanaBox.exe --manage-storage <request.json> <new-report.json>`. The response
includes a new `LeaseId`, native operation UUID, journal UUID and updated
catalogs. A legacy lease ID identifies its owned hive directory and session;
it is not a read-only layer antecedent or a scratch-disk ID.

The revisioned `legacy.json` ledger reserves both the disk and antecedents
before any filesystem or native mount mutation. A new randomly named owned
directory holds the legacy hives. Its saved directory identity is distinct from
the scratch directory witness and VHDX file identity. The disk mounts without a
drive letter, with a lifetime that persists beyond command-process exit. Native
initialization receives only the handle-derived writable volume path, the new
owned hive directory and ordered managed antecedents.

`HcsLayerAcquireLegacyLease` and `HcsLayerReleaseLegacyLease` take `Version`,
`Id` (the lease ID), `ConsumerId` and the current legacy `ExpectedRevision`.
Repeated acquisition by one owner never duplicates its reference. Distinct
owners share the initialized session without another initialization or mount.
Releasing a foreign owner fails. Releasing a nonfinal owner changes only the
reference set. Releasing the final owner publishes a new native operation and
detaches the owned disk; successful release requires observing it unloaded.

A consumer UUID identifies a logical owner under the administrator authorization
boundary. It is not a credential or process ID. Releasing a session retains the
VHDX, hive directory, ownership witnesses and operation journals. It does not
declare that failed initialization succeeded, and does not provide a remount or
resume claim for a Released record.

## Native legacy export

Export requires a Ready initialized session with exactly one remaining owner.
Other owners must release their references first. The selected owner uses:

```json
{
  "Version": 1,
  "Action": "HcsLayerExportLegacyWritable",
  "Id": "44444444-4444-4444-8444-444444444444",
  "ConsumerId": "33333333-3333-4333-8333-333333333333",
  "ExpectedRevision": 5,
  "Folder": "C:\\Example\\EmptyProtectedExport"
}
```

The destination must be an empty Administrators/SYSTEM-protected local directory
outside the store. Its ancestors and directory are pinned, and its identity is
recorded in the request journal before native export. The writable volume and
hive identities must still match. Native export receives both source locations
and the same antecedent order. Success retains the initialized mounted session
and its owner. Failure retains the destination files as well as the source data;
there is no recursive cleanup or automatic retry.

## Failure evidence and explicit recovery

The store lock serializes both native calls and publication. Progress is durable:

1. Reserved → HiveIntent → HiveReady.
2. MountIntent → Mounted → InitializeIntent → Initialized (Ready).
3. ExportIntent → Initialized for a successful export.
4. DiskDetachIntent → Detached (Released) for final release.

Mounted and later active stages require a canonical volume GUID path and a
volume-root file identity. The VHDX identity, disk-directory identity and known
hive-directory identity are immutable. Existing metadata cannot substitute
another disk, root, hive folder or antecedent list during acquire, export or
recovery. Directory and file pins remain open while native operations execute.

Every non-Released record retains its disk and antecedents. Product admission
guards refuse scratch format, delete or discard and antecedent export or
destruction while those holds exist, including Pending/Uncertain records.
Overlay creation checks legacy disk holds, and legacy creation checks overlay
disk holds; the two workflows cannot enroll the same active scratch disk.

Native failures leave Uncertain with the owner and HRESULT. Interrupted calls
leave their last durable intent Pending. Each request retains a separate
`legacy.<UUID>.json` journal containing its owner, prior record, operation
identity, hive evidence, native progress and result. Export journals additionally
retain the destination witness. Recovery creates a new journal and operation
UUID, preserving the original failure evidence.

`HcsLayerRecoverLegacyLease` additionally requires the original remaining owner,
the exact current revision, the observed `ExpectedOperationId`, and confirmation:

```json
{
  "Version": 1,
  "Action": "HcsLayerRecoverLegacyLease",
  "Id": "44444444-4444-4444-8444-444444444444",
  "ConsumerId": "33333333-3333-4333-8333-333333333333",
  "ExpectedRevision": 8,
  "ExpectedOperationId": "55555555-5555-4555-8555-555555555555",
  "Confirmed": true
}
```

Recovery only detaches the identity-pinned owned disk. It never retries
initialization/export, remounts the disk, deletes hives, destroys a layer or
repairs uncertain filesystem contents. If the exact disk handle already reports
unloaded, that observation can complete recovery without mounting it. Before
any owned MountIntent was published, an unexpectedly loaded disk is refused.
Failure retains the owner and all holds. Successful cleanup records Released
and retains all data and previous journals for inspection. A final publication
error can leave the prior durable record Pending even after native disk detach;
refresh catalogs and use explicit recovery instead of guessing native state.

The implementation reuses the existing identity-pinned owned VHD primitive and
thread-scoped volume privilege guard. It does not invoke overlay APIs. No actual
legacy mount, initialization, export, recovery or UI interaction has been
verified on the development host. API availability and catalog tests alone are
not host integration acceptance.

## Official references

- [HcsInitializeLegacyWritableLayer](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsinitializelegacywritablelayer)
  specifies the writable mount root, separate legacy hive folder, antecedent
  layer data and optional initialization settings.
- [HcsExportLegacyWritableLayer](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsexportlegacywritablelayer)
  takes the mounted writable location, hive folder, export destination and
  antecedent data.
- [AttachVirtualDisk](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-attachvirtualdisk)
  describes VHD attachment rights and volume-management privilege requirements.
- [Virtual disk attachment flags](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-attach_virtual_disk_flag)
  describe suppressing drive letters and retaining an attachment after handles
  close. Both legacy HCS functions list Windows 10 version 1809 and Windows
  Server 2019 as their minimum versions.
