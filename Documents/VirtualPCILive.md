# Live Virtual PCI Add and Remove

Each configured PCI instance now has Add to running VM and Remove from running VM buttons. The overview has Inspect live PCI state and Settle pending PCI operation. These act on the owned live runtime and preserve the editor's ordinary next-creation configuration workflow. Reload settings after a successful live change before saving other edits.

Interactive operations use the existing HcsProcessOwnerQueue. Connected workers use the authenticated runtime-control pipe with ExpectedInstance. Managed service operations retain the selected registration and route through the same worker owner. No path creates, starts, replaces or silently rebinds a runtime to make a live request work. Every mutation carries the owned HCS name, runtime GUID, generation, inspected revision and a fresh request GUID. Remove carries the exact inspected active device; Add carries the typed edited device and requires an absent instance. Add reuses the create-time native catalogue/schema provider for the incoming device only.

The native default backend opens the exact HCS system in its namespace, verifies runtime identity and Running state, creates a real HCS operation and calls [HcsModifyComputeSystem](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsmodifycomputesystem). It submits only Add or Remove at VirtualMachine/Devices/VirtualPci/{instance}; Remove omits Settings. Submission acceptance is separate from [HcsGetOperationResult](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsgetoperationresult) terminal completion.

## Durable settlement

The fixed virtualpci-live.json catalogue lives in the existing machine-protected HCS metadata store. Its lock, protected ancestors, atomic replacement, flush and readback are reused. Entries are scoped by namespace, owned kernel name and runtime GUID. No caller supplies a journal path. A 48 KiB request cap, 1,024 request IDs per epoch and 16 MiB catalogue cap bound storage.

The state machine publishes Intent and then Submitted durably before the first native dispatch. It retains the owned system and operation handles and observes the terminal result. A successful result publishes NativeSucceeded before attempting configuration persistence. Configuration replacement compares the expected bytes, recognizes an already-published identical target, and saves the typed PCI map. Committed is published last. A native failure publishes NativeFailed with its HRESULT and leaves the prior assignment map unchanged.

If configuration or journal publication fails after native completion, the runtime remains frozen. Settle retries publication and configuration settlement; it does not issue another Modify. The current request is replayable only with the identical payload. Earlier request IDs remain in durable history and cannot be reused with a changed revision. UI or pipe timeouts are not evidence of native failure: use Inspect and Settle instead of issuing another Add or Remove.

If the retained operation is still pending, Settle polls that same handle. If the owner disappears and only Submitted remains, no PCI readback is invented and the request is never replayed. The same runtime stays frozen. The dedicated Force power off inspected epoch button captures the inspected runtime GUID, generation, owner PID and process creation time before confirmation. Cancel is the default. Those exact fields remain in the confirmed request; refreshing a service/pipe binding cannot substitute a replacement owner. The owner queue compares them to its current proof before invoking the actual owned runtime termination method.

Termination submission does not retire the PCI fence and never claims that the PCI request was cancelled. A separate termination-accepted latch binds the runtime GUID and generation; graceful shutdown or save pending is not that proof. ComputeSystem::Terminate's accepted callback records it immediately after native acceptance and before waiting. A wait or stopping-status publication error cannot clear it, so a fresh confirmed force request does not resubmit the accepted termination. An immediate native rejection leaves acceptance false and permits an explicitly requested retry.

Only AcceptExit's matching owned generation can clear the accepted latch and retire the PCI manager. Old exit notifications cannot clear a newer epoch, and startup cannot discard an unretired acceptance. A dedicated observed-exit generation prevents an ordinary not-running flag from being used as exit proof or an exited epoch from recreating its old manager. Pending handles transfer to the detached reaper and the durable journal remains. Then a new runtime epoch can start from persisted configuration. Old epoch records cannot authorize work in that new epoch. The reaper retains an abandoned accepted operation and its system lease until a terminal result, without borrowing the destroyed runtime or changing metadata.

Other runtime mutations, checkpoint work, clone and migration work are fenced while settlement is pending. Explicit termination remains available for recovery. Saved execution state, saved-state continuation and clone/migration eligibility exclude active physical PCI devices. This follows the external DDA platform limitations; NanaBox never disables a PnP device or invokes host dismount, mount or assignment preparation.

## What the result means

HcsCompleted means HCS returned a successful terminal operation result. MetadataCommitted separately requires both configuration settlement and final journal publication. GuestReadiness is always NotVerified; driver loading, guest device enumeration and DMA operation are not claimed. OperationHandleRetained, NativeHResult, Phase, Frozen and Recovery expose the actual settlement state. Inspect is observation; Settle performs only retained-handle polling and metadata settlement.

This is a source draft with a real native default backend and product call sites. The coding task ran no tests, builds, native provider queries, HCS operations, VMs, device preparation or administrator commands. Local unsupported hardware was not probed. Independent mock validation belongs in the separate validation report and does not establish platform acceptance.

A selected-instance Inspect reports publication only for the exact instance
spelling in the owner's current journal request. It distinguishes an
unconfirmed configuration commit from an unconfirmed final journal
publication after the configuration update completed. Older replies with
only owner-wide phase fields and replies for a different selected device
do not attribute publication to that device. This is not device readback.
