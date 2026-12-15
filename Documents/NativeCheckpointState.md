# Native checkpoint guest and runtime state

The native checkpoint manager can rename a selected restore point by its
immutable ID and the listed catalog revision. Rename updates only its label.
The current runtime owner handles the running case; other requests require
stopped ownership. It does not rewrite VM configuration, checkpoint branches
or backing files. Refresh after a revision conflict or finish a pending
checkpoint operation before retrying.

See the [version and contract ledger](NativeCheckpointStateVersions.md) for the
specific SDKs reviewed and the unresolved independent live-state export.

Stopped capture copies configured guest state (`.vmgs`), runtime state, and, for Standard checkpoints, saved execution memory into checkpoint-owned files. Restore copies retained files into a new restore directory instead of letting a running VM modify checkpoint files. An explicitly transient guest or runtime state is restored by creating a new empty HCS state file in that directory, rather than reusing the VM's current default state file.

Running production capture requires more than guest filesystem quiescing: persistent guest/firmware and runtime state need a consistent cut. Supported non-GPU VMs now use [temporary execution continuation](NativeProductionContinuation.md): pause while the guest lease is valid, save RAM solely for the original guest's continuation, close the owner, capture independent guest/runtime files and disk children, then continue the exact saved guest and confirm thaw. The retained production checkpoint contains no RAM. GPU configurations remain rejected because the existing GPU save path resets devices instead of preserving their execution state. The direct live disk-pivot backend still has no documented independent persistent-state export. ActualMode distinguishes production from any explicitly permitted Standard fallback.

Microsoft documents `SaveType: ToFile` as saving memory and device state, and `SaveType: AsTemplate` as saving device state and placing the source in a state from which systems can be cloned. AsTemplate changes the source lifecycle and does not provide a production checkpoint's independent persistent-state export. Copying a live VMGS file, pausing CPUs, or freezing guest filesystems is not treated as proof of such an export.

New records carry a versioned `StateCapture` witness for retained guest, runtime, and memory state. Older records lack this witness and are displayed as unknown. A legacy restore is refused if its saved configuration omits guest/runtime state that the current configuration uses: that record cannot prove whether the omitted state was intentionally transient or lost during capture. Its files are retained. A pending online capture retains its original configuration, so recovery refuses publication when that original configuration proves persistent state was omitted. No missing witness alone changes or deletes an older checkpoint.

References: [HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference), especially GuestState, SaveOptions, SaveType, and RestoreState; [HcsSaveComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcssavecomputesystem). The installed Windows SDK declares the empty-state-file APIs, not an independent live VMGS export API.
