# Native HCS live migration implementation record

Date: 2026-12-01. This work did not execute migration, networking, VM, host
management, builds, or tests. No guest private data or credentials were read.

## Storage consistency gate

HCS live transfer migrates memory. A local disk pre-copy does not capture writes
made after that copy and cannot establish a consistent destination disk at the
handoff. No shared-storage consistency provider or replication final-cut provider
is currently implemented. Plan and Inspect therefore report
`StorageConsistencyVerified: false` and `ForwardMigrationEligible: false`.

Initialize, Start, Transfer, Finalize and CommitTarget fail closed before peer
acquisition or forward native/target side effects. No administrative boolean,
confirmation or hardware eligibility flag can bypass this condition. Inspect,
target fencing and the original source's fenced Recover/ResumeRecovered remain
available subject to their existing identity, phase and native-result checks.
This gate is a necessary correctness restriction, not completion of the storage
handoff feature; a real storage provider must be implemented before enabling the
forward path.

## Verified native contract

The installed Windows SDK 10.0.26100.0 `um/computecore.h`, lines 338–372,
declares the four migration entry points. Every signature is
`HRESULT WINAPI(HCS_SYSTEM, HCS_OPERATION, PCWSTR options)`:

* `HcsInitializeLiveMigrationOnSource`
* `HcsStartLiveMigrationOnSource`
* `HcsStartLiveMigrationTransfer`
* `HcsFinalizeLiveMigration`

The implementation dynamically imports these functions from system32
`computecore.dll`. Missing exports fail closed. This is an HCS workflow;
VMMS, PowerShell `Move-VM`, and native raw JSON passthrough are not substitutes.

Microsoft's published source provides the actual options and socket resource:

* [migration schema](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/migration.go)
* [HCS migration implementation](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/v2/migration.go)
* [socket resource URI](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/resourcepaths/virtualmachine.go)
* [VM migration state handling](https://github.com/microsoft/hcsshim/blob/main/internal/controller/vm/vm_migration.go)
* [two-sided migration controller](https://github.com/microsoft/hcsshim/blob/main/internal/controller/migration/controller.go)

Initialize uses `Origin: Source`, `MemoryTransport: TCP`. Start uses
`NetworkSettings.SessionId` and a real socket attached with
`HcsAddResourceToOperation(HcsResourceTypeSocket,
"hcs:/VirtualMachine/LiveMigrationSocket", socket)`. Transfer uses
`Origin: Source`. Finalize uses `Origin` and `FinalizedOperation: Stop|Resume`.
Microsoft's implementation resumes the compute system separately after a
Resume finalize. `ResumeRecovered` implements that separate operation.

## Owner workflow and journal

`HcsMigrationRequest.h` accepts a closed typed request vocabulary. It accepts
neither credentials nor transport handles, raw options, command lines, or file
paths. Mutation requests require `ExpectedRuntimeId`, canonical session,
request and target IDs, `ExpectedRevision`, `ExpectedPhase`, and explicit
`RequireConfirmation: true`. The caller must additionally enforce the existing
runtime broker's `ExpectedInstance` and serialized owner queue.

`HcsOwnedMigrationManager.h` retains the scoped source handle, verifies the
native runtime epoch, and implements Initialize, Start, Transfer, Finalize,
Recover, and ResumeRecovered. Plan/Inspect report export presence separately
from real host verification. The protected administrative store contains
`native-live-migration.json`; intent and revision are published before native
submission. A submitted operation returns Accepted with Completed false.
Inspection polls the retained operation before advancing its durable phase.
Repeated request IDs do not resubmit the same operation. Owner loss leaves
Pending/Intent/Uncertain evidence and never reconstructs success from names.

Start requires an authenticated internal `TargetLease`, a matching source epoch
and session, verified destination admission, destination-start acknowledgement,
and retained socket lifetime. Finalize requires destination transfer completion
while the destination remains stopped/paused, then submits source Stop finalize.
Native operation completion plus a fresh `HcsWaitForComputeSystemExit` query on
the retained exact-epoch source handle establishes the durable SourceStopped
phase. A separate confirmed `CommitTarget` request rechecks source exit, persists
TargetCommitIntent and sends the authenticated SourceStopped receipt. Only this
receipt permits destination finalize/resume. Inspect may publish Completed after
observing the already-authorized destination Running acknowledgement, but never
activates it. Unknown source Stop completion leaves the destination fenced.
A disconnected target commit becomes TargetCommitUncertain and cannot authorize
source recovery.
Recovery requires destination fencing, rejects a running destination, finalizes
the source with Resume, then separately resumes a paused source. A failed or
ambiguous operation stays uncertain. No disconnect implicitly cancels, resumes,
terminates, or deletes a VM. Pending operation/system/peer lifetimes are retained
until process exit if their owning manager is destroyed.

The owner must reject ordinary state-changing VM operations while
`HasSubmitted()` reports migration restriction. A pending native operation must
remain inspectable. Runtime creation is not a peer enrollment mechanism.

## Target admission boundary and remaining work

The source native backend and typed owner workflow are implemented. Separate
peer enrollment, authenticated transport and target agent modules provide the
service-side implementation of `TargetLease`. The default empty lease returns
ERROR_NOT_SUPPORTED before any source migration
API is called. Internal `PeerState` values are trusted service-agent evidence,
not user-supplied declarations; exposing them through management JSON would
bypass admission and is unsupported.

A deployable target agent must authenticate the existing owner and bind both
runtime instances and the migration session; reserve independently admitted
storage, devices and networking; create the destination with the documented
migration initialization options; start it with `DestinationMigrationOptions`
and the real migration socket; run destination transfer and finalization;
verify running/exit state; provide durable peer acknowledgements and fencing;
and securely retain/revoke the lease. A target address or boolean confirmation
alone satisfies none of these requirements. The source module intentionally
does not claim this agent exists.

The published source also contains `HcsCancelLiveMigration`, which the installed
26100 public SDK does not declare. This implementation does not invent its ABI.
Recovery cannot interrupt a still-pending native transfer: the retained transfer
must settle first. It also cannot safely recover from a stopped source, lost
operation provenance, or unavailable fencing evidence by claiming success.

## Verification ledger

* SDK signatures and Microsoft source/schema: read and reconciled.
* Source changes: static inspection only; no compilation or tests requested.
* Real migration: not run; no second host was available.
* Old-OS missing-export behavior: implemented by dynamic binding, not exercised.
* Hardware, device, storage, socket, destination-agent compatibility: unverified.
* Credential transfer: absent from the request and backend contracts.
* Product request routing: owner integration is performed separately; this
  module does not alter RuntimeService, RuntimeControl, VMRuntime or NanaBox.cpp.

No export-presence result, accepted request, or durable journal entry establishes
successful cross-host migration. Only verified native and peer completion can
establish that result.
