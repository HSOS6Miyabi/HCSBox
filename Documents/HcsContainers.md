# Managed HCS containers

NanaBox exposes a typed native management workflow for **process-isolated Windows containers**. It has its own registrations, kernel identities, runtime epochs and retained operation journal. VM configuration and Additional HCS JSON do not register or manage containers.

The administrative entry points are `HcsContainers::Execute` and `--manage-container <absolute-request.json> <new-absolute-report.json>`. Both use the same dispatcher. The command does not elevate itself. Request and report paths must pass the existing headless command file checks; the output must be a new `.json` file. No actual container or host-storage acceptance is claimed by the implementation. Builds, isolated-host lifecycle checks and crash/recovery checks remain required.

## Prepare resources explicitly

An administrator must first select or create an HCS namespace profile, import compatible immutable Windows container layers, and explicitly initialize a writable container layer using those same ordered parents. Use the existing managed layer workflow for these steps. Container registration only accepts managed layer IDs: it cannot import an arbitrary folder, initialize or format a disk, change host networking, assign a device, or execute a host command.

A scratch VHD in `disks.json` is a different resource from an initialized writable container layer. A formatted scratch disk alone does not satisfy container registration. HostProcess containers, Linux/utility-VM containers, HostedSystem, host filesystem mappings, custom security descriptors and arbitrary HCS JSON are excluded from this initial typed surface. Native HCS may reject incompatible layer/host versions; that failure remains in the container journal.

Each writable layer has one exclusive registered consumer. Immutable layers can have several container consumers. All selected directories are pinned and checked against their persisted identity witnesses. References remain acquired while a registration exists, including after shutdown and on failures. Layer deletion/export cannot bypass those references.

## Request contract

All requests are JSON objects with `"Version": 1` and one action below. Unknown fields are rejected. GUIDs must be canonical nonzero GUID strings. Every mutating lifecycle request requires `Confirmed: true`, the exact current `ExpectedRevision`, and, after registration, the returned `Id` and `ExpectedEpoch`. Each response includes the new revision and registration. List responses only show registrations owned by the caller's actual Windows token SID.

| Action | Additional fields |
| --- | --- |
| `HcsContainerCapabilities` | None; export availability and unverified-host status only |
| `HcsContainerList` | None |
| `HcsContainerRegister` | `ExpectedRevision`, `Confirmed`, `Configuration` |
| `HcsContainerStatus` | `Id`, `ExpectedEpoch`; observation only |
| `HcsContainerCreate` | `Id`, `ExpectedEpoch`, `ExpectedRevision`, `Confirmed` |
| `HcsContainerStart` | Same lifecycle fields |
| `HcsContainerStop` | Same lifecycle fields; graceful shutdown of a running container |
| `HcsContainerTerminate` | Same lifecycle fields; explicit force termination of a created/running container |
| `HcsContainerDelete` | Same lifecycle fields; release ownership references after scoped HCS absence is confirmed |
| `HcsContainerRecover` | Same lifecycle fields plus `ExpectedOperationId` from the retained latest journal entry |

`Configuration` has exactly these fields:

```json
{
  "NamespaceId": "11111111-1111-1111-1111-111111111111",
  "LayerIds": ["22222222-2222-2222-2222-222222222222"],
  "WritableLayerId": "33333333-3333-3333-3333-333333333333",
  "MemoryMB": 1024
}
```

Use actual selected managed resource IDs. Parent order must match the writable layer's initialization record. A namespace is a naming scope; it grants no Windows authorization.

## Lifecycle and retained failure state

Register acquires layer ownership without creating an HCS system. Create publishes a new generated kernel ID and management epoch before submitting native creation; the returned epoch replaces the prior `ExpectedEpoch`. Create does not start the workload. Start opens the exact scoped object and verifies `SystemType=Container`, the registration-specific native Owner, and HCS RuntimeId. Status, shutdown, termination, deletion, recovery and process binding use those same identity checks. Missing exports, foreign owners, owned VMs, changed runtime epochs and inaccessible objects are rejected; scoped requests never retry against the global namespace.

The journal is published before every native lifecycle mutation, and before layer references are acquired or released. A failed/timed-out call becomes `Uncertain`; a crash can leave `Pending`. Neither state permits automatic retry, re-creation or resource deletion. The journal retains old failures and operation nonces even after recovery. Storage is the existing protected, exclusive layer store, with a separate `containers.json` catalog. Catalog revisions serialize administrative updates with layer ownership changes. The bounded catalog/journal refuses further mutation on exhaustion rather than discarding audit history.

Recover requires the current revision, management epoch, latest operation nonce and explicit confirmation. It reads the exact scoped native identity, repairs only this registration's managed references, and records the observed Created/Running/Stopped state. It never replays native creation, shutdown, process launches or input. A successful scoped enumeration is required to infer absence; an API error is never treated as absence. Resources stay referenced after recovery, until a separately confirmed Delete. When the selected interrupted operation was already Delete, recovery can finish its reference release and tombstone after confirming native absence, without reacquiring released resources or touching their subsequent consumers.

HCS systems are ephemeral after stopping. Another Create first proves the old scoped identity absent and assigns a fresh kernel ID and epoch. Delete does not invent an HCS delete API: it verifies absence, releases only the registration's references and retains a Deleted tombstone. It does not delete the layer data or scratch disks. If a container exits independently, Status reports that recovery is needed; Recover can reconcile a Created/Running/Stopped registration using its latest operation nonce. Automatic cold restart is excluded.

## Hosted dependency recovery

Assume the parent can disappear as soon as the protected child dependency is
durably `Released`, even if the outer container catalog write failed. An
explicit recovery checks the retained child ID, child epoch and selected
parent/owner identity and obtains fresh scoped native absence. A prior durable
release then reconciles the outer catalog without reopening the old parent,
releasing its providers again or trusting another incarnation. If the sandbox
no longer references the deleting registration, its later reuse or deletion
does not prevent recording the original container tombstone. A reference
still held by the registration requires the usual exact Ready sandbox proof;
an unreadable or inconsistent ownership record is not treated as release.

Interrupted Stop/Delete cleanup can continue only for the same protected
operation, receipt and exact running parent. A durable `Cleaning` marker
precedes provider effects and cannot be rewritten as a live child after
contradictory readback. Each provider still refuses an ambiguous native result. Child absence is verified before and after cleanup;
no recovery submits another native create/start/stop. The enclosing
registration updates only its own references using the latest protected
layer catalog, after provider cleanup has published. It does not restore an
older catalog snapshot with guest mount receipts that were already released.
Absent observation alone does not clear an unacknowledged Create or release
its resource references.

If hosted mounting completed before the native Create intent was published,
an explicitly confirmed Recover can release that staged mount and keep the
registration. It requires the exact child epoch, scoped absence before and
after cleanup, the same running parent and the complete acknowledged storage
receipt. The sandbox returns directly to the same registration without
becoming unowned between writes. This does not reissue any child operation or touch credentials,
guest networking or device forwarding. Missing or ambiguous mount results
remain fenced. Once the provider confirms release, a lost outer publication
can be reconciled from the same receipt without replaying a completed removal.

## Rebinding an inactive hosted container

`HcsContainerRebindParent` requires the same confirmed revision, ID and epoch
as Delete, plus a `Parent` selection (`ManagedId` and `ExpectedInstance`).
The new running WCOW utility VM must be another verified instance of the same
managed parent, owner, namespace and creator configuration. A stopped child
requires an exact release record; a registration that never attached does not.

Rebind preserves the old release record and does not open the old parent. Status,
re-creation and deletion can read that historical release only after verifying
the child epoch, retained rebind journal, resources and both protected parent
archives. A live or unfinished attachment cannot transfer to another instance.
The child must still be absent from the scoped inventory. A subsequent Create
uses a fresh child epoch; no old cleanup is replayed.

`Tests/HcsHostedRecoveryPolicy.Tests.cpp` covers the journal transitions. On
a compatible Windows test host, stop a hosted child, restart its parent,
rebind the stopped registration and check for `ReleaseRecorded`. Verify
separately that Start in the hosted dialog creates a new child epoch and that
Delete after a rebind removes only the registration references. These native
checks remain pending.

## Container processes

For a long-lived in-process management host, `HcsContainerProcessBind` takes `Version`, `Action`, `Id`, `ExpectedEpoch` and returns a `ControlSessionId`, HCS `RuntimeId` and catalog revision. `HcsContainerProcess` additionally requires `ExpectedRevision`, `ExpectedControlSession` and a typed `Request` from the existing [guest process contract](HcsGuestProcesses.md). The nested `ExpectedRuntimeId` must equal this container's HCS runtime. Bind and each command verify the running owned container first. Stream reads, writes, EOF, signals, resize, termination and release reuse `OwnedProcessManager`; they never launch on the host or target another VM.

Process mutation submissions are journaled. Process handles, stream buffers and launch request deduplication belong to that management process; they are not durable process recovery. When it closes/restarts, the old control-session ID is rejected and processes are not automatically adopted or relaunched. The one-shot CLI does not provide a persistent interactive process controller across invocations. A persistent UI/service controller and isolated-host end-to-end process acceptance remain follow-up work; this interface alone does not claim those gates passed.

## Official contracts

- [HCS lifecycle overview](https://learn.microsoft.com/virtualization/api/hcs/overview): resources must be prepared by the application; stopped systems are ephemeral.
- [HCS schema reference](https://learn.microsoft.com/virtualization/api/hcs/schemareference): Container, VirtualMachine and HostedSystem are separate compute-system definitions.
- Microsoft generated schema: [ComputeSystem](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/compute_system.go), [Container](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/container.go), [Storage](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/storage.go), [Layer](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/layer.go).

During native recovery, an absent scoped enumeration is not proof that an unacknowledged Create failed if no exact runtime was previously observed. Recovery retains the operation and its mappings as uncertain until definitive evidence is available; it does not resubmit Create. Enumeration rows with malformed IDs or ambiguous spelling of the owned ID also cannot authorize absence-based cleanup.

Recovering an interrupted Process operation reports the original journal ID and an unknown process outcome separately from container reconciliation. A matched running container permits a fresh exact bind and explicit inspection; it does not prove that the original launch, write or signal ran, recover lost stream handles, or authorize replay.
