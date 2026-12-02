# HCS container storage layers

The layer manager uses the native ComputeStorage APIs, separately from virtual
machine SCSI disk attachment. Container layers are not VM checkpoints.

## Ownership and transactions

The administrative store uses `ProgramData\NanaBox.HcsLayers` when its ancestors
are trusted. A new store falls back to `ProgramFiles\NanaBox.HcsLayers` if those
ancestors fail ownership/ACL validation. A previously created fallback store is
reused even if the original location later becomes trusted. Existing stores are
never moved or hidden, and two existing locations require explicit resolution.
The backend does not repair ancestor permissions. Scratch responses expose the
selected `StorageRoot` to the administrative caller. The store owns new,
randomly named directories and records volume/file identities. Existing folders
cannot be enrolled as deletable layers. Catalog access requires an elevated
administrator, private Administrators/SYSTEM ACLs, pinned local ancestors and an
exclusive process-held lock file. Catalog publication flushes a new file before
an atomic replacement. A crash leaves its existing reservation pending.

Antecedent layers retain their order and must be ready read-only layers. Parent
records precede children; duplicate IDs, cycles, deleted live dependencies and
unrecognized catalog versions are rejected. Consumer references prevent mutation.
Native calls start only after publishing a pending operation and unique operation
identity. Failed native calls are uncertain even if the HRESULT is explicit:
partial disk mutations are possible. An interrupted operation is not retried or
cleaned up automatically. Native destroy success also requires observed directory
absence before the catalog records deletion.

Import/export folders must be protected local folders outside the store. Export
requires an empty folder. Import pins all descendants, rejecting reparse points,
hard-linked files, foreign ACLs and sources exceeding the bounded entry count.
No recursive fallback deletion runs on failed imports or exports.

## Native command line

Run from an elevated shell:

```powershell
NanaBox.exe --manage-storage C:\Example\request.json C:\Example\new-report.json
```

The request uses the same typed actions as the dialog. For example,
`{"Version":1,"Action":"HcsLayerVirtualDiskList"}` reads the scratch disk
catalog. Creation uses `HcsLayerCreateVirtualDisk`, `CapacityBytes` and the
catalog's `ExpectedRevision`; formatting/deletion additionally require `Id` and
`Confirmed: true`. Layer operations use their existing action schemas.

Both filenames must be ordinary local fixed-volume files with trusted ownership
and no reparse points or hard links. The request is held read-only, is limited to
64 KiB and 16 nesting levels, and the report must be a separate new `.json` file.
The CLI directly invokes the shared native dispatcher; it accepts no PowerShell
commands, arbitrary executables or caller-supplied native handles. A zero exit
code indicates success; rejected requests and uncertain native operations return
a nonzero exit code and structured error information. Failures before validating
the new report path are written to standard error. If a report write fails after
a mutation, inspect the revisioned catalog before retrying. This interface does
not establish that the dialog's mouse interaction has been tested.

## Implementation status

The typed API adapter covers fourteen ComputeStorage exports and reports missing
exports individually. The current transaction backend implements read-only layer
import, writable layer initialization, export and owned layer destruction. It is
connected to the welcome page and host management dispatcher. The same dialog
also provides creation and confirmed formatting of managed scratch VHDX disks.
`HcsLayerVirtualDiskList`, `HcsLayerCreateVirtualDisk` and
`HcsLayerFormatVirtualDisk` and `HcsLayerDeleteVirtualDisk` use a separate
revisioned `disks.json` catalog;
scratch disks are never offered as initialized read-only layer antecedents.
Creation accepts a capacity from 64 MiB to 16 TiB, in whole MiB, and creates a
new dynamic VHDX under an owned random directory. Formatting accepts only a
catalog disk ID and explicit confirmation, verifies the saved file identity and
unmounted state, then calls `HcsFormatWritableLayerVhd`. It does not accept a
filename, native handle, physical disk or existing VM disk. A missing format API
is rejected before reserving an operation. Confirmed deletion additionally
requires an exclusive DELETE handle with a fresh identity check; active consumers
cause a refusal. Deletion marks only the exact VHDX file, then verifies absence
before recording `Deleted`. Its directory, ownership witness and metadata remain
for audit. Preflight refusals leave the persisted catalog unchanged. Failed or
interrupted destructive operations remain uncertain and trigger no fallback
cleanup or automatic retry.

Managed writable storage-filter leases now have typed acquire, release and
explicit recovery workflows, described in [HcsStorageFilterLeases.md](HcsStorageFilterLeases.md).
Container lifecycle has a separate typed workflow described in
[HcsContainers.md](HcsContainers.md). These implementations still require
compatible-host integration acceptance; code and exported APIs alone do not
prove successful attachment or container operation.

Owned formatted scratch overlay leases now have a separate typed workflow; see
[HcsOverlayLeases.md](HcsOverlayLeases.md). Native mount, overlay attachment and
failure recovery remain unverified on this host. Legacy writable ownership and
recovery have a typed workflow described in [HcsLegacyWritableLeases.md](HcsLegacyWritableLeases.md).
Managed base-OS setup and layer-VHD mount workflows remain incomplete. No actual container-layer
import, initialization, export or destruction has been verified on the
development host.

On Windows 10 build 19044, the native scratch CLI passed dynamic creation,
revision/confirmation/foreign-ID rejection, busy-disk refusal without a catalog
change, and confirmed deletion with file-absence verification. The new-store
fallback left ancestor ACLs unchanged. Formatting a blank 64 MiB disk returned
`0x80070057` despite the export being present; that disk remained `Uncertain`
and was not retried. A separate fresh 1 GiB disk passed formatting and confirmed
deletion. These results qualify that tested layout, not every possible disk size;
an exported function alone is not evidence of a supported disk layout or size.

References:

- [Microsoft storage API overview](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/apioverview)
- [HcsImportLayer](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsimportlayer)
- [HcsDestroyLayer and its privileged deletion behavior](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsdestroylayer)

## Explicit discard after a failed scratch operation

`HcsLayerDiscardVirtualDisk` is a destructive recovery choice for a managed
scratch disk left `Pending` or `Uncertain` by creation, formatting or deletion.
It requires `Id`, `ExpectedRevision`, the observed `ExpectedOperationId`, and
`Confirmed: true`. The dialog exposes it separately as “Discard failed scratch
disk”. It never retries formatting or changes an uncertain disk to Ready.

The store lock excludes a still-running operation. Only an unreferenced writable
scratch record without parents or live children qualifies. The protected directory
witness, persisted file identity and exclusive DELETE lease must still match.
Recovery deletion does not parse a potentially damaged VHDX or attach it; an open
consumer prevents deletion. The pending destructive operation is persisted before
file disposition, and Deleted still requires observed file absence. Metadata,
ownership witness and directory remain. Missing metadata, a replaced file, and
an already absent file are refused rather than guessed or recursively cleaned.
On Windows 10 build 19044, an isolated 64 MiB scratch disk whose format operation failed was retained as `Uncertain`. Missing confirmation and a mismatched operation nonce were rejected without changing the catalog. A confirmed discard with the exact revision and operation nonce marked that new record `Deleted` and verified only its owned VHDX was absent; metadata and the ownership witness remained. Pre-existing catalog records and the earlier uncertain disk were unchanged. This validates the tested failed-format recovery path, not arbitrary damaged-disk recovery or container-layer mutations.
