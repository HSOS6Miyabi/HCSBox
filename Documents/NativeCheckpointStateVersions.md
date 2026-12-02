# Native online persistent-state capture version ledger

Reviewed 2026-12-02 against this fork. This ledger separates an SDK declaration,
a documented contract, the presence of a host implementation, and successful
integration acceptance. A newer SDK or Windows build alone does not establish
that online production checkpoints can capture persistent guest/runtime state.

## Required independent live export operation

The outstanding operation must capture the current persistent guest state
(`.vmgs`) and runtime state (`.vmrs`) at the same guest-quiesced multi-disk cut,
without retaining RAM, changing the source into a clone template, restarting
the guest, or allowing the guest to modify the retained checkpoint state. It
must provide durable output and completion evidence usable after a process
crash. The current `SupportsNativeOnlineProductionStateCapture` accepts only
configurations without persistent state paths; it does not implement this
outstanding independent live-export operation for persistent-state VMs. The
[production continuation backend](NativeProductionContinuation.md) instead uses
supported RAM save/restore as temporary material for non-GPU VMs; it does not
need independent live export and does not retain RAM in the checkpoint.

## Version evidence

| Surface | Observed version | Evidence | Online persistent-state capture conclusion |
| --- | --- | --- | --- |
| Installed ComputeCore SDK header | 10.0.19041.0 | Save and empty-state-file creators are declared. | No independent guest/runtime-state snapshot/export declaration found. Host operation was not tested. |
| Installed ComputeCore SDK header | 10.0.22621.0 | Same state creators/save entry point; saved-state CPU compatibility query also declared. | No independent guest/runtime-state snapshot/export declaration found. This does not prove all Windows 11 implementations lack private facilities. |
| Installed ComputeCore SDK header | 10.0.26100.0 | Same state operations; source migration APIs are separately declared. | Migration declarations are not a persistent-state production-checkpoint export contract. No state-capture integration acceptance was performed. |
| Microsoft win32metadata ComputeCore header | commit `71033001b4479c6566546b68d32276e70a8d68b9`, SDK update to 10.0.26100.6584 | [Pinned official header](https://github.com/microsoft/win32metadata/blob/71033001b4479c6566546b68d32276e70a8d68b9/generation/WinSDK/RecompiledIdlHeaders/um/computecore.h) | No independently callable guest/runtime-state snapshot/export declaration found. No minimum supporting Windows build can be assigned from this evidence. |
| Microsoft hcsshim | commit `9f2b89b9b95afa9cf036d5d61519185c0dc9e1a7` | [SaveOptions](https://github.com/microsoft/hcsshim/blob/9f2b89b9b95afa9cf036d5d61519185c0dc9e1a7/internal/hcs/schema2/save_options.go), [GuestState](https://github.com/microsoft/hcsshim/blob/9f2b89b9b95afa9cf036d5d61519185c0dc9e1a7/internal/hcs/schema2/guest_state.go), [Save implementation](https://github.com/microsoft/hcsshim/blob/9f2b89b9b95afa9cf036d5d61519185c0dc9e1a7/internal/hcs/v2/system.go#L683) | The save wrapper calls HCS Save; these sources provide no independent live persistent-state capture method. |

Installed SDK header SHA-256 values, for reproducible declaration review:

| SDK | ComputeCore.h SHA-256 |
| --- | --- |
| 10.0.19041.0 | `EFE09C5331F587BFF5CA869C7347C39B51601F4AA09D355B7A95B69E6563AEE0` |
| 10.0.22621.0 | `643685D5A85D24CBC4F9027EDEE05BD7EA752207531C190629F31AA80C05DC1B` |
| 10.0.26100.0 | `740B439A859A0D2E7606DD35908972D16183DA323403333BCC06CBE46F3CD614` |

The local ComputeCore DLL's file-version metadata was 10.0.19041.7844. This was
a read of file metadata, not an API capability probe or a state-capture test.
Do not turn it into a claim that every newer Windows build supports the missing
operation, or that the missing contract is specific to Windows 10.

## Contracts that do not establish the required operation

* [SaveType and SaveOptions](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#savetype) describe ToFile (memory and device state) and AsTemplate (device state plus a source template lifecycle transition). SaveStateFilePath selects the saved-state destination; it does not expose a separate VMGS export destination or an online guest-state backing-file pivot.
* [HcsSaveComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcssavecomputesystem) lists Windows 10 1809 / Server 2019 as its minimum, but its running-state error and save semantics do not establish GPU-PV capture-and-continue support.
* [HcsPauseComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcspausecomputesystem) promises paused execution. Neither it nor the published PauseOptions promises a VMGS/VMRS flush, an independent persistent-state snapshot, or a released file handle suitable for a coherent copy.
* [HcsModifyComputeSystem's supported resource paths](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsmodifycomputesystem#remarks) do not document guest/runtime-state backing-path replacement. A Settings value of type Any is not evidence that arbitrary ResourcePath values are supported.
* [GuestState.ForceTransientState](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#gueststate) changes files into startup templates for transient in-memory state. It does not export a running VM's current persistent state.
* hcsshim's [VMGS copy during initialization](https://github.com/microsoft/hcsshim/blob/9f2b89b9b95afa9cf036d5d61519185c0dc9e1a7/cmd/containerd-shim-runhcs-v1/pod.go#L27) occurs before CreateWCOW and Start. It does not justify copying a live backing file with shared read access.
* [BackupRead](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-backupread) reads file streams and security data. It provides no HCS consistency or multi-file cut contract. Similarly, a successful file open, equal sizes, unchanged timestamps, or matching two reads cannot prove that buffered device state was included.
* [Hyper-V VSS backup](https://learn.microsoft.com/en-us/windows/win32/hyperv_v2/backing-up-and-restoring-virtual-machines) describes the VMMS writer coordinating its VM components. There is no cited contract here for enrolling an independently managed native HCS instance in that writer or obtaining its state-capture evidence.

## Implementation admission for a future backend

A future backend may target newer Windows independently of this local host.
Before enabling it, record the exact callable ABI, documented state semantics,
minimum build/schema, and the backend's capability discovery result. Wire its
capture into the existing protected operation before declaring CutConfirmed:

1. Prepare private output paths and registry creation intents owned by the VM's configuration; retain any real native asynchronous operations until terminal completion.
2. Bind the native state capture to the retained source runtime epoch and the guest freeze deadline, including the disk cut. Reject unknown or partial state capture without publishing a complete checkpoint.
3. Acknowledge the successfully created guest/runtime artifacts using their actual file identities and durable completion evidence. Preserve these references in the operation payload and the immutable checkpoint configuration; retain RAM absence.
4. Store exact output identities and native completion evidence before publishing NextConfiguration. Recovery reuses those operation outputs; it does not recapture later state or invent completion from a pathname.
5. Keep the original guest running, resume its normal devices, and thaw only after the complete transaction is durable. Report actual production mode only after every prerequisite is satisfied.

This is an admission design, not an implemented or accepted state-capture
backend. The unresolved dependency remains the real platform primitive and its
consistency contract. Stopped capture and Standard fallback are separate
existing capabilities and do not complete the online production requirement.
