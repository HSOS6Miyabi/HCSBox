# HCS clone and template management

Use `NanaBox.exe --manage-hcs-clone <request.json> <new-report.json>` from an existing administrative session. Both paths must be absolute local files; the report must be a new separate JSON file. This command does not elevate or start an unselected source.

The stopped-source actions are `CloneStoppedPlan` and the separately confirmed `CloneStopped`. Independent virtual-disk clones currently support **VHDX**. The plan reads each attached virtual disk's actual storage type and rejects legacy VHD with `ERROR_NOT_SUPPORTED` before reserving clone metadata or creating any output. Execution applies the same gate before any disk-creation intent. This restriction does not remove checkpoint consolidation's existing VHD1 support. Read-only optical images use the separate file-copy path.

The live source path is selected through the protected runtime service registration: top-level `Action` is `HcsCloneStatus` or `HcsClone`, and `Id` is the selected registered machine ID. Optional `Root` and `ServiceName` select the installed runtime service. Arbitrary native handles, source configuration paths, guest configuration documents, and target disk paths are rejected.

First send `{"Action":"HcsCloneStatus","Id":"<managed-machine-id>"}`. It returns the exact `Instance` (runtime ID, worker PID, process creation time, generation). Subsequent live `HcsClone` requests must include that `ExpectedInstance` and a nested typed `Request` with `Version:1`, `Action`, and `ExpectedRuntimeId` from that instance.

Nested actions:

* `Plan`: returns catalog `Revision`, actual source state, template eligibility, and the source side effect. Read-only.
* `List`: returns the retained template operations for this source kernel identity, namespace, and runtime epoch. It does not inventory other VM names or guests.
* `Inspect`: requires `TemplateId`. It observes an existing template and polls any retained native operation; it never repeats a save.
* `SaveAsTemplate`: requires fresh `RequestId`, `ExpectedRevision`, `ExpectedSourceState:"Paused"`, and `RequireConfirmation:true`. Pause the selected source through its ordinary managed runtime control before submitting. A pending checkpoint, pending power transition, unapplied configuration edit, GPU assignment, physical disk, or opaque additional HCS settings prevents the save.
* `PrepareForClone`: accepts the same confirmation fields and returns `ERROR_NOT_SUPPORTED`; no source mutation occurs. The public SDK inspected here has no supported callable PrepareForClone API.
* `CloneCreate`: this **live template** route returns `ERROR_NOT_SUPPORTED`. A template alone does not prove independent writable storage and target admission. The separate stopped-source clone workflow is responsible for those operations.

`SaveAsTemplate` invokes the real `HcsSaveComputeSystem` with `SaveType:"AsTemplate"`. Microsoft documents this as saving device state and moving the source into a state from which other systems may be cloned. This changes the source's lifecycle; it is not an ordinary snapshot or a completed clone. Success requires both native completion and an observed `SavedAsTemplate` state on the same retained source epoch. After native submission, the worker allows template inspection, status, and force termination only. It does not resume or restart the prepared source automatically.

The protected HCS artifact store retains `clone-templates.json` and generated `template-<id>.vmrs` files. Intent is durably journaled before file creation or native submission. Incomplete operations retain `Pending`/`Uncertain` state and files, never silently retry or delete them. A client timeout is not proof that the source remained paused. Reconnect to the same instance and inspect it before any further action. The journal carries source identity and operation metadata; it does not publish guest command output or arbitrary native event documents.

A repeated `SaveAsTemplate` request with the same request ID and complete typed payload returns its retained outcome even when the original catalog revision has advanced. Reusing that ID with a different action, revision, source pre-state, runtime ID, or confirmation is rejected. Older journal entries without a retained payload remain inspectable; they require `Inspect` instead of replay because their original request cannot be proven.

Platform support is decided by the actual HCS operation and observed state. Unsupported hardware or host versions fail; no schema field or export-name guess is treated as native success. No writable source disk or source identity is assigned to a live clone target by this module.

References: [Microsoft HCS schema reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference) (`SaveOptions`, `SaveType`, `RestoreState`); locally installed Windows SDK `10.0.26100.0/um/computecore.h`. The schema's `PrepareForClone`/`GetCloneTemplate` operation attribution names do not constitute callable API declarations.

This change was reviewed by source inspection only. No build, VM operation, or automated test was run.
