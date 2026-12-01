# Read-only guest shutdown readiness

```powershell
NanaBox.exe --query-guest C:\Example\machine.7b shutdown C:\Example\shutdown-readiness.json
```

The `shutdown` resource queries the guest service's shutdown capability through
the same lightweight `GuestLifecycle/QueryShutdown` path used before a normal
power operation. The command itself performs a read-only query. It reports the
guest's current permission, selected shutdown implementation and boot identity
without initiating a shutdown or performing the full GPU/library inspection.

Use the actual running worker's configuration path, including its protected
snapshot when managed by a runtime service. The existing process, creation-time,
HCS epoch, configuration and report-file checks apply. A successful report proves
the query completed for that epoch; it does not prove a future shutdown will
complete. A connection timeout remains an error and does not trigger a retry
with the full diagnostic query.

An older guest service that explicitly rejects `QueryShutdown` with its legacy
unsupported-operation response may use the existing single compatibility query.
This compatibility behavior is shared with normal VM shutdown; no arbitrary guest
command or caller-supplied resource settings are accepted.

The Linux guest lifecycle dialog uses this lightweight check for its initial
view and refresh. Full GPU and platform observations run only after selecting
“Inspect GPU and platform support”. Both views keep the same runtime identity
checks; a diagnostic failure does not trigger a power action.
