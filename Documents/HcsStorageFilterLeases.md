# Managed writable storage-filter leases

The administrative layer manager and `--manage-storage` dispatcher now expose
`HcsLayerAttachStorageFilter`, `HcsLayerDetachStorageFilter`, and
`HcsLayerRecoverStorageFilter`. These operate only on existing owned `Writable`
container-layer IDs from `catalog.json`. Scratch VHDX records, physical disks,
arbitrary folders and caller-supplied handles are not accepted. This workflow
does not establish container runtime attachment or legacy/overlay mount support.

Every request requires `Version: 1`, `Id`, `ConsumerId` (a nonzero UUID), and
`ExpectedRevision` from a fresh `HcsLayerList`. The consumer UUID is a durable
logical lease owner under the existing administrator authorization boundary;
retain it to release the lease. It is not a credential or an OS process ID.
The dialog provides an editable owner UUID and preselects a recorded owner when
releasing or recovering a selected layer.

For example, after creating a writable layer and reading its catalog revision:

```json
{
  "Version": 1,
  "Action": "HcsLayerAttachStorageFilter",
  "Id": "11111111-1111-4111-8111-111111111111",
  "ConsumerId": "22222222-2222-4222-8222-222222222222",
  "ExpectedRevision": 8
}
```

The first owner publishes a Pending attach intent, unique operation UUID and
reference together, then invokes the native API. A repeated acquisition by that
owner is idempotent with the current revision. Additional distinct owners add
references without reattaching. Releasing a nonfinal owner removes only its
reference; releasing the final owner publishes a detach intent and retains that
reference until native success. A foreign release is refused. Active references
block ordinary layer mutation and deletion. Live layer dependencies continue
to retain their read-only antecedents.

After successful final detach, the catalog retains the last detach operation
and its result but clears the filter owner. A subsequent container registration
can acquire a normal reference without erasing that receipt. Those references
are not filter leases: the filter dialog will not offer detach for them, and
the backend rejects filter acquisition, detach and recovery while any runtime
reference remains.

The store's exclusive lock serializes catalog publication and native calls.
Every request verifies and pins the owned layer directory and all antecedent
directory identities before publication. The native API receives only these
managed paths. Both API exports must exist before a request is reserved. Export
availability does not establish host support for a particular layer layout.

A failed native attach or detach leaves `Uncertain` and retains its owner;
a crash after intent publication leaves `Pending`. Neither phase is retried
automatically. Recovery requires the same `ConsumerId`, exact current
`ExpectedRevision`, exact observed `ExpectedOperationId`, and `Confirmed: true`:

```json
{
  "Version": 1,
  "Action": "HcsLayerRecoverStorageFilter",
  "Id": "11111111-1111-4111-8111-111111111111",
  "ConsumerId": "22222222-2222-4222-8222-222222222222",
  "ExpectedRevision": 10,
  "ExpectedOperationId": "33333333-3333-4333-8333-333333333333",
  "Confirmed": true
}
```

Recovery always requests native detach, publishes a new operation UUID and
clears the remaining reference only on success. If the API cannot establish
successful detachment, the record remains uncertain. There is no forced catalog
reset, inferred absence, recursive cleanup or failed attach retry.

Each request retains a separate protected `filter.<UUID>.json` journal containing
the original layer record, owner, directory witness, revision and operation
identity. Native results are written before final catalog publication. Recovery
uses a new journal and preserves the original failure evidence. A journal left
at Intent or NativeReturned is evidence of an interrupted publication, not proof
that native state matches the intended result. On any report/publication error,
refresh the catalog before a new request. References and phase in `catalog.json`
remain the authority for mutation admission.

Implementation has been inspected without executing native operations or builds.
No filter attach/detach/recovery, UI interaction or host support is claimed as
verified on the Windows 10 development host. Legacy writable mount leases,
overlay leases, and other container-layer recovery paths remain separate work.

Official references:

- [HcsAttachLayerStorageFilter](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsattachlayerstoragefilter)
  defines the owned root and ordered antecedent layer-data parameters.
- [HcsDetachLayerStorageFilter](https://learn.microsoft.com/en-us/virtualization/api/hcs/Reference/HcsDetachLayerStorageFilter)
  detaches the storage filter from that layer root.
- [HCS API overview](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/apioverview)
  identifies these as writable container-layer storage functions. Both APIs list
  Windows 10 version 1809 and Windows Server 2019 as minimum versions.
