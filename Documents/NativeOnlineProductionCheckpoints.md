# Native online production checkpoints

### Unreleased publication guard

Stopped recovery now checks the operation ID **and** the base/current
catalog revisions. A published operation must agree with the intended
configuration and the operation-specific catalog state. A stale journal,
reverted configuration, inconsistent checkpoint or unexpected graph is a
conflict: keep the journal and investigate ownership and disk identities.
This check does not prove a live pivot, successful thaw or safe cross-process
recovery. Do not force a second save to clear an outstanding operation.
See [continuation acceptance](ContinuationAcceptance.zh-CN.md).

This document describes the live disk-pivot backend. The separate
[temporary execution-continuation backend](NativeProductionContinuation.md)
handles supported non-GPU VMs with persistent state by saving and restoring the
original execution state while keeping RAM out of the production checkpoint.
Its implementation and integration acceptance are tracked separately.

The live disk-pivot path prepares differencing VHDX children before the
guest freeze, verifies the guest lease around each disk pivot, and switches SCSI
attachments while HCS remains Running. It does not save RAM or GPU state. The
standard checkpoint path still requires supported execution-state capture.

Each child is created in an owned protected directory on its parent volume.
Checkpoint catalog and configured storage-location handling remain separate.
A synthetic live HCS test verified a child in a subdirectory using the relative
parent locator `..\parent.vhdx`, current parent write generation, normal chain
opening, same-address attachment update, sector inheritance and child write
isolation. This is evidence for that disk primitive, not the full checkpoint.
Arbitrary cross-volume child placement remains unimplemented: the tested live
parent-path repair encountered sharing violation. Multiple parent volumes do not
require placing every child on the catalog volume.

The coordinator journals each disk as Prepared, Attempted and Confirmed before
publishing CutConfirmed, the configuration and the checkpoint catalog. The
Attempted witness is written at native submission, after local request
admission and a fresh guest lease check. Confirmed is written after observed
terminal HCS success, before the post-pivot lease RPC. Early preflight failures
therefore keep the disk Prepared; a timeout or crash after durable Attempted
still requires authoritative attachment evidence. A native result does not
by itself prove guest consistency.
Pending online operations block ordinary resume and device configuration reload.
The guest is allowed to thaw only after catalog and configuration publication.
The publisher retains the protected journal and artifact intents in
`OnlineAwaitingGuestThaw`. Exact acknowledgement advances that journal to
`OnlineGuestThawRecorded` before retirement. The token never enters the journal.

If the first acknowledgement is lost, **Retry guest thaw** reuses the original
running owner, runtime generation, catalog revision and in-memory capability.
The guest briefly remembers successful thaw replies for the exact nonce, token
and epoch. A retry never repeats a disk pivot or starts/resumes a VM. If the
runtime or its capability is gone, stop and release that owner. Existing
**Recover** can validate the published, fully confirmed cut without claiming
the old guest thawed. Unknown or partial attachments still require authoritative
reconciliation; absence of a runtime is not evidence of which disk won a pivot.

Each pivot and the final cut require fresh guest status bound to the runtime
epoch, operation nonce and freeze token, within a conservative lease deadline.
An independently opened, identity-checked HCS watchdog attempts pause and then
termination before the deadline. This is best-effort failure containment, not a
hard real-time guarantee or cancellation of an accepted native operation. Pending
native operations retain their observers until terminal. A stalled native call
can therefore keep the owning operation waiting.

Remaining acceptance includes full disposable-guest freeze/pivot/thaw, GPU-PV,
multiple disks, injected partial failures, low space, guest lease expiry, host
interruption, stopped recovery, and restore readback. Live firmware/VMGS state is
not captured by this disk-only path; firmware-dependent restore behavior remains
unverified. No production guest freeze or checkpoint is claimed by this document.