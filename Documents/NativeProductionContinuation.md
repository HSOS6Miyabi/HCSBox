# Production capture using temporary execution continuation

Native VMs without assigned GPUs, physical passthrough disks, or opaque expert
devices can capture a running production checkpoint using their supported
execution-state save path. This is a separate backend from the live disk-pivot
backend. The guest is briefly suspended and recreated from its exact saved
RAM; it is not shut down or cold booted, and the actual mode remains Production.

The runtime first obtains a real guest freeze lease. SaveAndStop's synchronous
Pause completes before the host validates the original lease deadline and
runtime generation. That paused, still-quiesced moment is the capture cut.
Guest CPUs, including their watchdog, cannot execute between that moment and
continuation. The subsequent RAM save, release of the old owner, guest/runtime
file copies, and offline disk pivot need not fit within the guest's short
freeze window. They use a separate five-minute host transaction deadline.

The native save uses an independently opened, epoch-checked HCS handle and
operation. Finite waits check the host deadline. On expiry, cancellation is
requested, its actual HRESULT is recorded, and a separate five-second settlement
budget is observed. If the result remains Pending or Unknown, the request returns
an explicit pending error. PowerTransition skips rollback, RAM deletion and
resume; the guest is not thawed. The runtime retains the exact HCS system and
operation handles, source epoch and RAM target. A bounded, process-lifetime
registry (64-context admission limit) keeps unsettled contexts alive even if the
request or runtime object is destroyed. It uses no background worker or callback
capturing the runtime. Contexts are closed only after terminal observation;
retention is not reported as cancellation or capture success.
A confirmed successful native save remains authoritative even when the deadline
expires during settlement. The runtime first publishes its continuation state
and settles the saved owner; later deadline handling uses saved-state recovery
rather than resuming the original owner as if saving had failed.

The pre-freeze identity query has a five-second wait and the same five-second
settlement budget. A pending read-only query is retained without marking the
source as a mutating save, creating a checkpoint journal, or pausing the guest.
Production retries inspect that same context without an unbounded wait; ordinary
VM operations are not fenced as though RAM saving had begun. Explicit native
pending-save reconciliation remains a separate recovery boundary; terminal
observation alone does not authorize resuming the source.

Microsoft's [HcsCancelOperation documentation](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcscanceloperation)
currently specifies E_NOTIMPL. [HcsCloseOperation](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcscloseoperation)
frees tracking resources and is not a cancellation/completion witness. No newer
Windows build is assumed to implement cancellation. The bounded waits do not
promise a hard real-time bound on arbitrary platform calls.
Synchronous host storage operations check the deadline at phase boundaries;
they are not represented as forcibly cancellable operations.

A protected Create operation is journaled before guest freeze. Its paused-cut
witness and temporary RAM destination are recorded before native save. After
the saved configuration is durable and the source has been terminated, the
same operation continues through CaptureStopped. Checkpoint state files are
independent copies, while the active configuration temporarily references the
original continuation RAM. The retained checkpoint's SaveStateFile is empty:
RAM is not copied into its checkpoint directory or published in its restore
configuration. The temporary recovery dependency is not concealed or removed
before the original execution state is consumed. Ordinary saved-state cleanup
handles it after successful continuation.

After the original execution state is restored, the new HCS transport routes a
thaw request carrying the original epoch, nonce and token. The guest may have
already thawed via its watchdog after resumption; explicit thaw acknowledgement
is still required before reporting capture success. A cold boot, an assumed
thaw, or an unavailable original RAM image is never substituted. If capture
fails, same-process recovery reconciles the exact pending journal before
continuing the saved guest and reporting the original capture failure.

The host does not persist the guest's thaw token in checkpoint metadata. After
a host-process crash, a new process therefore cannot automatically claim to
own the saved freeze lease. The continuation journal and RAM are retained and
generic recovery refuses to report success. A separate authenticated lease
recovery workflow is still required for that boundary. The feature is not a
claim of fully automatic recovery across loss of the original host process.

## GPU boundary

GPU rejection is a device-preservation policy, not evidence that all HCS saves
on the current or older Windows release are unsupported. The fork's existing
ordinary SaveAndStop removes GPU assignment before pause; Start adds it again
after native start. Its release history describes GPU-PV VM state saving using
that device-reset behavior. It does not preserve GPU execution contexts or
prove transparent continuation of GPU tasks. Production continuation keeps
GPU configurations rejected. A future explicit GpuResetRequired opt-in would
need a separately described reset contract and independent acceptance; it must
not be presented as preserved GPU execution state or enabled by a guessed OS
version threshold.

The [state version ledger](NativeCheckpointStateVersions.md) still describes the
missing independent live VMGS export primitive. This continuation backend does
not require that primitive. Runtime acceptance, saved-state restoration, guest
lease behavior and failure recovery require separate validation; source changes
alone are not integration acceptance.

## Pending operation reconciliation

The publication callback sets the power-transition fence before its first
fallible step after successful native saving. Publication or termination failure
therefore retains the fence, RAM and journal instead of permitting ordinary
resume. A later terminal native result is not sufficient to clear that fence.
Typed same-process Inspect/Reconcile actions are integrated; see
[Pending production-save recovery](PendingProductionSaveRecovery.md). Review
identified failed-target retirement and termination-acceptance gaps; their
follow-up fixes are integrated with targeted template/source verification but
still require native runtime acceptance. Retained context is not cancellation.
Cross-process lease recovery is also incomplete. These are product recovery
gaps, not evidence that a retained operation was cancelled successfully.