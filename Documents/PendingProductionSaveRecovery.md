# Pending native production save: original-process reconciliation

### Unreleased publication guard

Stopped recovery now checks the operation ID **and** the base/current
catalog revisions. A published operation must agree with the intended
configuration and the operation-specific catalog state. A stale journal,
reverted configuration, inconsistent checkpoint or unexpected graph is a
conflict: keep the journal and investigate ownership and disk identities.
This check does not prove a live pivot, successful thaw or safe cross-process
recovery. Do not force a second save to clear an outstanding operation.
See [continuation acceptance](ContinuationAcceptance.zh-CN.md).

The working tree implements typed `InspectPendingProductionSave` and `ReconcilePendingProductionSave` checkpoint actions. Both require `Version: 1`, `ExpectedRevision` and `ExpectedRuntimeEpoch`; unknown fields are rejected. The epoch is the original source epoch, retained across saved execution continuation. These requests run on the authenticated original runtime owner queue. The same context is attached before native submission and preserved through every unconfirmed Publish, Terminate, exit, disk recovery, Start and thaw failure, including terminal native success.

Example request (replace the revision and epoch with the current management listing):

```json
{"Version":1,"Action":"InspectPendingProductionSave","ExpectedRevision":17,"ExpectedRuntimeEpoch":"01234567-89ab-cdef-0123-456789abcdef"}
```

Change only `Action` to `ReconcilePendingProductionSave` to continue the original guest. This action abandons the failed checkpoint request; it does not create a new checkpoint or infer successful cancellation.

The restricted process context retains the original guest lease, nonce, token, journal identity, configuration, generation and source exit observer. Nonce and token are never serialized in configuration, journal, inspection results or logs. Inspection reports native status and whether continuation and thaw were confirmed. A pending or unknown native result keeps the recovery fence.

After terminal native failure, recovery must confirm the exact original owner is still paused and its configuration unchanged. It restores mirrored network synchronization, resumes that owner, confirms thaw using the original capability, and retires its preparation journal. After terminal native success, recovery binds the exact RAM destination, publishes only the corresponding saved source configuration, records that publication in the original journal, requests termination and confirms original-owner exit. It advances that same protected journal to `ContinuationAwaitingThaw`, starts only the saved execution continuation under an exact original-process journal admission, and confirms thaw using the original capability. The journal remains durable throughout startup and thaw; only `CompleteConfirmedThaw` retires it. If the original request had already begun its disk capture, its exact saved-source configuration and storage phase remain in the process context. Recovery reconciles that original journal with `RecoverStopped`; continuation publication preserves the same durable fence until thaw. Recovery never starts a new disk capture. After native terminal and original-owner exit are confirmed, old owner handles are closed so the same HCS identity can host the saved continuation. The bounded registry slot and original guest capability remain retained until reconciliation and thaw complete. Merely closing native handles is never execution recovery.

Retries preserve the context when publication, termination/exit, saved continuation or thaw is unconfirmed. The original protected journal remains present until thaw is confirmed, including across the startup crash window. The manager also retains a process-context projection during any final metadata retry. A normal startup is fenced while this context remains. The manager exposes separate bilingual Inspect and Continue original guest execution choices and explains that no checkpoint is created.

If the original process or token has been lost, the action explicitly refuses to reconstruct the capability from disk. Preserve the journal and RAM. The stopped Recover action cannot substitute a cold boot, recreate a token or claim guest thaw.

Implementation limitations: owner classification deliberately accepts only a fresh exact-owner `State: Paused` response. Missing or unfamiliar native state stays fenced. A submitted termination that does not confirm exit stays fenced. The initial implementation compiled in Native195. Subsequent target cleanup, lease-release idempotence, termination-acceptance and recovery-entry fixes passed targeted production-template and source checks; full native runtime recovery remains unverified. Native196 did not produce a package because of an unrelated script-literal compilation error.
