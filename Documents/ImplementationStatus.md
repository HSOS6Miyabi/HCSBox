# Implementation and acceptance status

Updated 2026-12-03. This is a handoff ledger, not a declaration that every
HCS/HCN capability or production workload has passed acceptance.

## Build and integration baseline

The local Native197 coherent-package build completed successfully (exit 0). Its 19
manifest entries matched size and SHA256, and 128 application-source pins matched.
The application SHA256 was
`0136BA0F068BB09DF443DBA2631B3266DF00A00CD1240C442764569B07F2B9DB`.
This is a candidate-build witness, not a published release, an installation
receipt, or evidence for subsequent edits. Its captured base was ee009359 plus
the frozen dirty application snapshot. Original run-start metadata is retained;
a noncompiled CI-workflow change is separately recorded, and Tests-only files
are outside application pins. It is not a clean tagged release. Check current CI
before reproducing a result. Private deployment paths and guest identities are
intentionally kept outside this repository.

## Implemented changes and evidence

| Area | Current implementation | Evidence and limits |
|---|---|---|
| Checkpoint tree | Tree/listing, single-node and subtree removal, descendant reparenting, active-leaf handling, revision guards | Listing/graph-helper suite passed 36 checks. Coordinator crash/restore transactions and disk-full behavior require separate integration evidence. |
| Running production checkpoint | Non-GPU execution-continuation backend freezes the guest, saves temporary RAM, captures disks and persistent state, restores the original execution and confirms thaw; retained checkpoint excludes RAM | Capability suite passed 55 checks; external publication-fault fixture passed 3 cases. No full guest-consistency or multi-volume integration acceptance is implied. See NativeProductionContinuation.md. |
| Pending native save | Typed same-process Inspect/Reconcile retains the exact native context, RAM target, journal and original guest capability | Initial integration compiled in Native195. Follow-up target-retirement, accepted-termination and recovery-entry fixes were integrated afterward; targeted production-template tests and source review passed, including persisted-then-threw metadata retry. Full native recovery and host-process-loss lease recovery remain unverified. |
| GPU inventory/export | Linux inventory avoids Windows CIM association queries, requires adapter-owned loadable ELF evidence, resolves declared dependencies and preserves explicit selection completeness; export uses the same ELF filter | Parser and shared-filter fixtures passed, including non-native ET_REL firmware exclusion. A real-file scan found 50 loadable ELF payloads and no parser errors after the fix. Native195 normal Inspect succeeded with four roots and 50 ELF records; declared dependencies resolved, 11 guest dependencies remain unverified. Normal Export succeeded with the protected ProgramFiles fallback: 50 files / 1,093,930,768 bytes. Payload verification and isolated guest acceptance remain separate. Guest deployment, ABI and workload success remain unproven. |
| Workspace startup | Canonical per-workspace admission suppresses duplicate starts; retained child/owner state permits later retry; connecting to a running VM is independent | Repository fixture passed 18 checks and is wired into the candidate helper CI job. Real UI rapid-click behavior remains separate. |
| Service stop retry | Completed futures are consumed once; failed preshutdown attempts retry only with a new budget; ordinary STOP behavior is preserved | Extracted production scheduling lambda passed 13 mock checks. SCM/preshutdown and real owner recovery were not exercised by that fixture. |
| Guest-file host installation | Run/provider identity, type, order and branch-shape checks precede a fresh durable intent; mutation rechecks ownership | Source review accepted. Typed v2 Inspect/Recover/Abort and a separate recovery RPC endpoint are integrated; original v1 is preserved. Production-helper mocks passed 39 checks and RPC contract checks passed 32; real service/registry fault acceptance remains unverified. |
| Guest filesystem | Bounded protocol, root-contained guest operations, runtime/revision approval checks, read-only and writable callbacks | Atomic no-replace negotiation and opened-FID metadata/replacement cleanup fixes are integrated and published in ee009359. Targeted Windows Go and actual Native callback tests passed externally; The opened-FID case also passed on WSL2/ext4 using a confirmed single-test Linux binary. General writable mount acceptance and adversarial external rename/cleanup concurrency remain open. |
| NIC policies | MAC spoofing, DHCP allow/guard inverse, router guard, VLAN, bandwidth, VMQ, IPsec, mirroring and teaming are wired through applicable backends | Mapping/boundary and mocked VMMS suites passed. Protected-network/device-naming remain VMMS-only; unavailable native features are rejected. Tests do not prove hardware offload. |
| SCSI and disk controls | Controllers/locations, collision validation, physical identity preflight and QoS configuration | Pure topology, identity/parser and mocked QoS suites passed. DDA and physical-device execution are not tested on unsupported hardware. |
| Host network recovery | Restores owned-target IP prefix/SkipAsSource and route metric; retains strict switch identity checks; records recovery status | Recovery mocks passed under PowerShell 5.1 and 7.6.9 after correcting null backup-path binding. These are not real network-mutation acceptance. Partial SET without ownership proof remains unresolved; never weaken the gate to accept arbitrary subsets. |
| Console and serial | Start/reconnect path, pure remembered display scaling, separate power/network menus, COM0/1 HCS mapping and busy-pipe reporting | Independent named-pipe probe confirmed ready/busy(121)/missing(2). Current desktop inspection could not establish reliable visual evidence due integrity mismatch; an old visible executable is not evidence for a new build. |

## Important remaining work

- Finish isolated guest GPU installation and actual GPU workload acceptance;
  successful inventory and export do not prove guest ABI compatibility.
- Validate writable WinFsp and remaining external rename/delete concurrency;
  the atomic no-replace implementation itself is now published.
- Complete pending production-save reconciliation and lost-host lease recovery.
- Validate historical installation-intent recovery against the actual service
  and registry lifecycle; never discard partially applied ownership records.
- Validate host-network recovery end to end on an isolated host; retain an
  explicit unresolved outcome when switch ownership cannot be proven.
- Disk-quota exhaustion now shares the WaitingForSpace classifier. Seven
  extracted production predicates passed 70 checks; actual storage/journal
  interruption acceptance remains separate.
- The candidate CI job now invokes new helper fixtures, including startup
  admission, parser compatibility, GPU export filtering and network recovery.
  Verify the pushed workflow run; syntax parsing alone is not test execution.
- Complete native integration gates for live checkpoints, GPU-PV, multi-disk and
  cross-volume recovery, writable WinFsp, actual switch mutation and guest VSS.
  Unsupported hardware/OS cases belong in the ledger, not forced local probes.

## HCS/HCN capability coverage

Typed UI/model/creation paths exist for the implemented compute, memory,
network, storage and guest-service settings. Additional creation JSON is an
expert escape hatch; it is not typed feature coverage or host acceptance.
First-class file-backed PMem and VirtioSerial creation/configuration paths are
integrated and compiled in Native195; PMem physical backing/live modification
remain unsupported. VirtualPCI typed creation, read-only native admission and UI
compiled in Native197; the local unsupported DDA
hardware is not an execution test target. Live PCI request planning is not a live
executor. Base-OS setup/mount and Container Credential Guard currently remain
external drafts undergoing integration and failure-path review. Container
Credential Guard differs from Windows Credential Guard/VBS inside a guest.

HCN network modification now includes typed DNS, Extension, Subnet and IPSubnet
requests with CAS, ownership and version checks. Pure tests passed 57 checks and
13 source wiring checks; actual mutation acceptance remains separate. Endpoint
Port modification remains rejected without verified VM/port provenance. Network
mutation now uses durable ownership records rather than a name prefix alone.
The native internal WinNAT/configurable DHCP manager is now integrated after
Native195: typed/protocol tests, standalone worker/lifecycle compilation and UI
syntax checks passed. The complete application compiled in Native197; real host
operation and recovery acceptance remain pending. The existing
HCN ICS/DHCP editor is a separate feature. See
[Internal WinNAT and DHCP management status](HostNatDhcpManagement.md).
An exported HcnModifySdnRoute symbol alone is not a verified modification
contract. The upstream HCSShim route implementation explicitly uses delete and
create; retain the native-modify restriction until a supported request contract
is established. See the [HCSShim route implementation](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnroute.go)
and [HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema).

## Handoff discipline

Keep public documentation neutral. Do not commit private guest configurations,
credentials, serial logs, screenshots, validation outputs or local administrative
pipe details. Record the exact source revision and build used by each receipt.
Separate source review, pure/mock tests, real subsystem execution and end-to-end
acceptance. A stopped observation, stale PID, exported API, self-reported success
or green parser test is not authority to mutate or delete an object.
