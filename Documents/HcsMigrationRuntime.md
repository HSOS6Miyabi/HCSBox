# Native migration runtime control

The runtime service now routes `HcsMigration`, `GuestCrash`, and `HcsWerReport`
through the same serialized VM owner dispatcher used for power and checkpoint
operations. Each typed request requires the exact `ExpectedInstance` obtained
from the authenticated live owner's status. The broker rereads protected VM
registration, checks its HCS identity, and pins the worker process and creation
time before forwarding a request. None of these actions starts a missing worker.

Administrative command line entry points:

* `--manage-hcs-migration request.json new-report.json`
* `--run-hcs-migration-target TargetId`
* `--manage-guest-crash request.json new-report.json`
* `--manage-hcs-wer-report request.json new-report.json`

The source migration command accepts service actions `HcsMigrationStatus` and
`HcsMigration`. Status returns the current owner `Instance`; execution passes the
closed migration request under `Request`. The source owner performs local
revision, phase, confirmation and hardware checks before invoking the enrolled
peer connection factory. It matches source runtime, namespace and kernel identity
plus target and session, and rechecks the entire protected binding after the
authenticated connection is established. Plan and Inspect do not enroll or open
connections. Missing enrollment or unavailable native APIs fail closed.

The foreground target command accepts only a canonical target identifier. Endpoint,
certificate pins, disk identities and VM configuration come from the protected
administrative records; command line input cannot supply native handles, endpoints
or authentication assertions. Both hosts and target storage require independent
provisioning. This implementation does not copy disks between hosts.

After source initialization, ordinary power, device, process and diagnostic
actions are blocked until the migration restriction is resolved. `Finalize`
stops the source. The owner retains its handles and management pipe after the exit
notification so the operator can inspect and explicitly send `CommitTarget`.
Only a confirmed target Running acknowledgement allows final source-owner
cleanup. An uncertain stop or commit retains the owner and its recovery evidence.

Startup also checks this protected journal across all runtime epochs for the
same namespace and kernel identity, before any checkpoint, storage preparation
or HCS creation. A completed transfer continues to fence the old source identity.
Only an unambiguous never-submitted record or the existing verified source-resume
completion can permit startup. This version does not implement administrative
reconciliation to reuse a migrated source identity; it keeps startup blocked
rather than inferring target fencing or treating a new runtime epoch as release.

Crash diagnostics retain the owner and HCS callbacks during the bounded
CrashInitiated grace period. A real unconsumed report retains control for explicit
review, WER submission or local discard. A one-second owner-loop tick expires the
grace even when no new HCS notification arrives. Successful submission or discard
allows stopped-owner cleanup after its response is returned. There is no automatic
WER submission, migration commit, recovery, VM restart or target fencing.

This integration was statically reviewed. It has not been built or exercised
against a VM, migration peer, certificate store or network by the integration
author. Native export availability is distinct from real host verification.
