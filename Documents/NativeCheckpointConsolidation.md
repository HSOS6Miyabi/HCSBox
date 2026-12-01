# Native checkpoint consolidation

Native checkpoint deletion refuses the former in-place parent merge.
A VM's catalog cannot establish that a parent has no children belonging to other
VMs or unopened branches. A failed or interrupted legacy deletion remains
blocked, with its original files and operation journal retained.

`CheckpointDiskConsolidation.h` supplies the replacement disk-copy primitive. It
uses the official `CreateVirtualDisk` version-2 `SourcePath` operation with no
parent path and no full physical allocation flag. It verifies the Microsoft
provider reports a dynamically expandable standalone disk (provider subtype 3),
then checks backing-file identity, virtual size, storage type and sector size.
The source chain, including every resolved parent, is held against writes and
deletion during the copy. Directory handles also exclude ancestor rename and
reject reparse traversal. An incompatible open fails rather than weakening this
source exclusion. The primitive never invokes MergeVirtualDisk, rewrites parent
locators or deletes source, parent, child or partial output files.

The primitive and `NativeCheckpointConsolidation.cpp` transaction are wired into
the coordinator and project. The standalone-copy primitive has passed an
isolated real-VHDX readback test in
`Tests/CheckpointVhdxBranchReadback.Tests.ps1`: a 64 MiB dynamic parent, a
selected differencing child and an external sibling each received distinct
flushed sector markers. The test called the production `CreateStandalone`
helper, then verified the standalone contained the parent and selected-child
markers but not the sibling marker. It also verified the parent and external
sibling retained their data and backing identities. This establishes the
standalone-copy and branch-preservation behavior for that synthetic disk case.

The stopped-VM `NativeCheckpoint` action was also exercised through the
production runtime-service entry point using a synthetic dynamic VHDX and no
VM start. The isolated graph sequence created A, B and C, restored B, then
deleted B with `IncludeDescendants=false`. The resulting catalog retained A
and C, reparented C to A, and pointed the active configuration at A. Sector
readback confirmed the active restored state retained the base and A markers
but not later B/C markers; C's retained branch contained the base, A and B
markers but not C's later marker. This validates that cold graph/catalog
transaction for this synthetic one-disk case.

In this validation environment the Native147 empty/default bulk-storage path
was rejected because `C:\ProgramData` is owned by the interactive user and
grants an inheritable mutation ACE to BUILTIN\Users. No ACL was changed. The
graph transaction was then verified with a separate existing protected custom
location. Native148's fallback was tested with an empty `Location`: the new
bulk VHDX outputs were created under
`%ProgramFiles%\NanaBox.Checkpoints\<configuration-key>`, while the catalog
and operation journal remained in the fixed
`%ProgramData%\NanaBox\Checkpoints\<configuration-key>` metadata store. The
test used a fresh configuration key and found no existing catalog or bulk
directory to migrate. SDDL for `C:\`, `%ProgramFiles%` and `%ProgramData%` was
identical before and after the run.

The transaction keeps the stopped-VM ownership and protected catalog revision gates, then:

1. Persist a distinct `Consolidate` operation containing the exact current leaf,
   source identities, original configuration and fresh output intents before
   creating any disk.
2. Copy each current virtual disk to a fresh standalone output and journal its
   verified output identity. Existing parents and external children stay intact.
3. Preserve the journal and partial outputs on insufficient space. A retry must
   use a new target for any copy without a durably confirmed completion identity;
   the presence of a valid-looking VHDX alone cannot establish a finished copy.
4. Persist the complete next configuration and next catalog before switching the
   active configuration. Remove only the selected current leaf restore point and
   move its current-parent relationship to the retained ancestor.
5. Publish the catalog through the existing revision/operation transaction and
   complete only the matching `LastOperationId`. After a crash, accept only the
   exact original or recorded next configuration and verify every output before
   completing a recorded switch.

This approach can retire a restore point without changing a shared original
parent. It does not promise immediate host-space reclamation: old backing files
must remain until a separate provenance and dependency proof permits explicit
cleanup. Application UI must describe that retention accurately.

These tests do not cover RAM continuation, live-VM checkpoints, guest
production consistency, crash recovery, or behavior with multiple virtual
disks. No VM, host disk or production guest operation is implied by these
synthetic tests.

References: [CreateVirtualDisk](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/nf-virtdisk-createvirtualdisk),
[creation parameters](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ns-virtdisk-create_virtual_disk_parameters),
[disk information and provider subtypes](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ns-virtdisk-get_virtual_disk_info),
[creation flags](https://learn.microsoft.com/en-us/windows/win32/api/virtdisk/ne-virtdisk-create_virtual_disk_flag).

## GPU configuration and disk-only operations

A stopped VM with assigned GPUs can create and restore a disk-only checkpoint
when its configuration has no saved execution-state file. Cold consolidation
likewise retains the GPU configuration and never claims to save GPU state.
Assigned GPUs together with saved execution state remain unsupported; expert HCS
devices and physical disks retain their separate capability restrictions.

Running production capture currently uses temporary execution-state save for
continuation. A GPU-PV VM therefore still needs an independent live disk-pivot
implementation before online production checkpoints can be offered. A cold
checkpoint test does not establish that live capability.