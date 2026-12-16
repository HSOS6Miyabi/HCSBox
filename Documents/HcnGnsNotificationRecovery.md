# Mirrored HCN notification recovery

Native callbacks still enqueue/wake only. The existing serial mirrored-network
owner, for the same runtime epoch, owns every rebind and reconciliation. It
now retains a transport-recovery request across failed passes and across
worker pause/resume. A bounded inbox overflow may have discarded a service
disconnect notification, so overflow cannot be cleared merely by draining.
An epoch mismatch, a failed notification or drain, a disconnect, and missing
transport also request rebind. Failed drain does not keep redispatching the
old inbox: the owner retires its relay during the existing rebind. A relay
wake callback exception retries only after a bounded delay (interruptible by
retirement), rather than waiting for an unpromised acknowledgement.

Successful transport rebind is not evidence of synchronization. Only a
complete owner pass that reconciles mirrored endpoints and ports and
successfully marks GNS Synchronized clears the retained reasons. If a known
disconnect arrives during that pass, synchronization is not published.
General HNS network creation/deletion wakeups normalize reserved event flag
bits before comparing event types. This does not add ownership authority,
change route handling, or add a transport bypass.

The diagnostics include RecoveryPending and RecoveryReasonMask: overflow=1,
drain failure=2, wrong epoch=4, notification failure=8, disconnect=16,
missing transport=32. A successful recovery report can include the original
reason mask with RecoveryPending=false.

The deterministic fixture checks recovery state transitions and the
production call-site ordering. It does not build or exercise HCN. Batch
acceptance on an isolated Windows guest/runtime should cover native external
delete, disconnect or HNS restart during queue overflow, old-relay retirement
and correct epoch, and successful recovery after a failed rebind or full
reconciliation. Verify that unrelated HCN resources, endpoints and routes
are untouched, and that no callback-thread network mutation occurs.

The HCN Settings picker has a separate, read-only refresh path. It rejects an in-flight list when a new notification or selection revision supersedes it. A failed or malformed list clears the current selection and inspection snapshots rather than retaining stale controls. List retries use bounded backoff while the page remains open. If the callback reports a transport failure, stale choices are cleared and manual refresh is still available. These UI checks do not replace the backend's ownership checks.

HCN Settings retains property lookup failures in its diagnostic result, not in the actionable resource or reference lists. A kind-matching network/endpoint not-found result is tagged separately from other unverified errors. Refresh reselects only an exact verified surviving ID (or a newly created verified ID on successful create). If a selected endpoint reference disappears, the load-balancer edit snapshot is discarded. [Microsoft HCN HRESULTs](https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcnhresult) define the kind-specific lookup codes.
