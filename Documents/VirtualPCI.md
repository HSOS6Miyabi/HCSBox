# Virtual PCI configuration and admission

Virtual PCI is a typed creation setting. The settings navigation has a Virtual PCI devices section and one child for each instance. Each instance owns a Functions list, with a host DeviceInstancePath, a uint16 VirtualFunction (default zero), and an optional AllowDirectTranslatedP2P flag. Optional flags preserve omitted, false and true independently. Removing a row edits saved configuration only.

Saving VirtualPci promotes the NanaBox file version to 8 and retains the explicit HcsIdentity object or null discriminator. VirtualPMem and VirtioSerialPorts retain their independent v8 behavior and can coexist. The HCS document emits Devices.VirtualPci as an instance ID map. Raw AdditionalHcsSettings cannot replace VirtualPci or replace the Devices object with a scalar/null value. Instance IDs are resource path segments; case-insensitive duplicates and duplicate host path/function pairs are rejected. The 256 instance/function caps are NanaBox editor limits.

The minimum HCS schema is 2.3 for VirtualPci and Functions, and 2.4 when AllowDirectTranslatedP2P is present, including explicit false. Microsoft documents these fields in the [HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#virtualpcifunction). The optional PropagateNumaAffinity flag raises the required minor to 11. It is marked experimental by [Microsoft hcsshim](https://github.com/microsoft/hcsshim/blob/main/internal/hcs/schema2/virtual_pci_device.go); a schema number does not establish host support.

The native provider queries the installed system Hyper-V module's official Get-VMHostAssignableDevice command using its documented InstancePath filter. It imports the module by its absolute system path and resolves the exported command object, without profiles, remote sessions or dynamic command text. Only base64-encoded JSON data carries configured paths. Each configured host PnP identity must have one native catalogue result of the documented output type. Missing modules, query errors, absent or ambiguous entries, and insufficient HCS Basic schema reports reject startup before ownership, checkpoint, ACL or network work. The same catalogue/schema observation is rechecked immediately before the existing HCS create call.

Catalogue membership grants eligibility for HCS validation, not a guarantee that assignment or guest initialization will succeed. HCS remains authoritative for the requested function index, P2P and NUMA options. Resource preparation occurs externally. NanaBox does not call Dismount-VMHostAssignableDevice, Mount-VMHostAssignableDevice, Add-VMAssignableDevice, disable-PnP APIs, or a guessed preparation interface. The official [Get-VMHostAssignableDevice contract](https://learn.microsoft.com/en-us/powershell/module/hyper-v/get-vmhostassignabledevice) and [external DDA preparation workflow](https://learn.microsoft.com/en-us/windows-server/virtualization/hyper-v/deploy/deploying-graphics-devices-using-dda) remain distinct from HCS creation. This machine's unsupported hardware does not hardcode every host to reject.

The identity button performs only Configuration Manager reads. A device interface is resolved through its Device_InstanceId property; the present devnode's canonical PnP identity and status are then read. Editing the path clears the displayed capture. Capture proves identity at observation time, not isolation, ACS/IOMMU readiness, exclusivity, preparation, or assignability. The injectable Capture/Verify seam binds the returned identity to the requested path, verifies immediately and can recheck both configuration and device identity. The button now displays that helper's structured identity ledger. A separate Check native host admission button runs the catalogue/schema provider on a background thread and displays its structured eligibility or rejection ledger in a selectable text box. Runtime startup retains its own admission ledger, available through VirtualPciAdmissionLedger(). These are observation snapshots; startup always captures fresh evidence. Automatic durable persistence is not implemented.

## Live Add and Remove contract

[HcsModifyComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsmodifycomputesystem) documents Add and Remove at VirtualMachine/Devices/VirtualPci/{instance}, with a VirtualPciDevice Settings payload for Add and Settings ignored for Remove. The pure typed request builder emits only those operations and omits Settings on Remove. The owned runtime executor and explicit per-instance UI actions submit these requests; see [live settlement and recovery](VirtualPCILive.md).

PlanVirtualPciLiveRequest binds a plan to the owned VM identity and runtime epoch. Add requires an absent instance and checks the candidate complete map for duplicate device functions. Remove requires an exact instance ID and an expected device snapshot equal to confirmed active state. Both require negotiated schema support; a stale epoch, changed target or unsupported operation is rejected before dispatch.

The live executor now serializes work through the owned runtime queue, reuses native Add admission, retains HCS handles through terminal results, and publishes a durable operation intent before dispatch. Unknown outcomes freeze other mutations; metadata retries settle the known operation without replaying native work. A lost handle requires ending the old runtime epoch. HCS completion and guest readiness remain distinct; no undocumented PCI readback API is inferred.

## Implementation ledger

| Area | Source status | Platform evidence |
| --- | --- | --- |
| Typed parser, serializer, assembler and schema gates | Integrated in working tree | Typed/parser/schema mocks passed; compiled in Native197; no device execution |
| Settings section and per-instance navigation | Integrated in working tree | Source wiring reviewed; real UI/device acceptance pending |
| Read-only local identity Capture/Verify and structured ledger | Integrated in working tree | Mock identity/admission checks passed; no real device operation |
| Native catalogue/schema admission and create recheck | Integrated native provider and call sites | Provider mocks 24/0, wiring checks 12/0; no real device operation |
| Host DDA preparation | External supported workflow; never automated | Local host does not support the requested scenario |
| Typed live request construction, plan and native execution | Source draft with actual UI/runtime call sites | New live executor has no local platform acceptance claim |
| Durable live operation journal and metadata settlement | Source draft | Native once, retained unknown outcome and metadata-only retry design; see independent validation report |

Independent mock and source-contract verification covered the model, parser, schema, identity admission and provider. Native197 produced a verified complete package after correcting the unrelated Native196 management-script literal error. No local DDA, native device assignment, live Modify or guest driver readiness was tested. Unsupported local hardware is recorded rather than probed.

## Independent Linux guest observation

Guest Tool Linux lifecycle diagnostics may report `DeviceCapabilities.NonDisplayPciInventory`: a read-only list of non-display PCI functions from the Linux guest's sysfs. It reports the guest BDF, class, vendor/device IDs, and an optional driver basename. The GPU/display diagnostic remains separate. A missing inventory is distinct from an observed empty list; invalid rows, enumeration errors and limits are reported separately. At most 64 functions are listed after scanning at most 1,024 entries.

The inventory does not associate a guest BDF or vendor/device ID with a host devnode or a Virtual PCI record. It does not verify driver readiness, authorize an operation, or settle an unresolved HCS transition. Older Guest Tool builds, Windows, and the narrower shutdown readiness query omit the field.
