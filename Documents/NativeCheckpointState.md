# Native checkpoint guest and runtime state

See the [version and contract ledger](NativeCheckpointStateVersions.md) for the
specific SDKs reviewed and the unresolved online persistent-state operation.

Stopped capture copies configured guest state (`.vmgs`), runtime state, and, for Standard checkpoints, saved execution memory into checkpoint-owned files. Restore copies retained files into a new restore directory instead of letting a running VM modify checkpoint files. An explicitly transient guest or runtime state is restored by creating a new empty HCS state file in that directory, rather than reusing the VM's current default state file.

Online production capture requires more than guest filesystem quiescing: the persistent guest/firmware and runtime state must have a consistent capture mechanism. The current backend has no documented independent online capture mechanism for these files. It refuses online production capture when either persistent state path is configured. Normal NanaBox runtimes configure these files during startup. Selecting Standard, or allowing the existing explicit fallback policy, uses the saved-execution-state path; shutting down permits a production checkpoint without retained RAM. ActualMode continues to report which policy was used.

Microsoft documents `SaveType: ToFile` as saving memory and device state, and `SaveType: AsTemplate` as saving device state and placing the source in a state from which systems can be cloned. AsTemplate changes the source lifecycle and does not provide a production checkpoint's independent persistent-state export. Copying a live VMGS file, pausing CPUs, or freezing guest filesystems is not treated as proof of such an export.

New records carry a versioned `StateCapture` witness for retained guest, runtime, and memory state. Older records lack this witness and are displayed as unknown. A legacy restore is refused if its saved configuration omits guest/runtime state that the current configuration uses: that record cannot prove whether the omitted state was intentionally transient or lost during capture. Its files are retained. A pending online capture retains its original configuration, so recovery refuses publication when that original configuration proves persistent state was omitted. No missing witness alone changes or deletes an older checkpoint.

References: [HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference), especially GuestState, SaveOptions, SaveType, and RestoreState; [HcsSaveComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcssavecomputesystem). The installed Windows SDK declares the empty-state-file APIs, not an independent live VMGS export API.
