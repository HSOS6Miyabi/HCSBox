# Headless guest queries

```powershell
NanaBox.exe --query-guest C:\Example\machine.7b lifecycle C:\Example\lifecycle.json
NanaBox.exe --query-guest C:\Example\machine.7b system C:\Example\system.json
NanaBox.exe --query-guest C:\Example\machine.7b heartbeat C:\Example\heartbeat.json
NanaBox.exe --query-guest C:\Example\machine.7b shutdown C:\Example\shutdown-readiness.json
```

The example paths are placeholders. Pass the absolute configuration path actually
used by the running owner. A service-managed worker uses its protected catalog
snapshot path, which can differ from the source configuration's path. The command
does not search another VM, substitute the source path or start an unavailable
runtime. Configuration and report must be separate ordinary local files; report
names use `.json`.

Only the four fixed resources are accepted. `lifecycle` reads Linux platform,
service and GPU capability observations; `system` reads guest system information;
`heartbeat` reads the integration service heartbeat. `shutdown` uses the lightweight
read-only shutdown capability query; it does not request shutdown. The command reuses the
existing query APIs. It accepts no guest command, executable, arguments, resource
settings, credentials or caller-provided runtime identifier. An unknown resource
is rejected before contacting a runtime or guest.

New guest tools include `Data.Network` in the `system` report: a bounded local
interface inventory with names, indexes, Ethernet MAC addresses and IPv4/IPv6
addresses, prefix lengths and IPv6 scope IDs. Collection uses OS interface APIs,
without shell commands, DNS queries or network probes. `Available` distinguishes
an API failure from an empty inventory; `Complete: false` indicates a collection
limit. These are guest observations at query time, not a reachability test or
authority to contact another system. Older guest tools may omit the field.

Run as the elevated runtime owner. A protected SYSTEM worker is accepted only
with protected platform-owned configuration and executable files. The command
retains the selected owner's OS process handle, creation time and SID, binds the
worker status to the selected configuration, and reads `RuntimeId` through the
existing HCS compute-system properties API. It confirms the same running HCS
epoch, owner instance and configuration content after the guest query. A stale,
stopped, paused, replaced or changing runtime does not yield a successful report.
Caller-owned/platform-owned file permissions, aliases and hard links are checked;
paths cannot redirect the query through reparse points.

Success writes versioned JSON with `Success`, `Resource`, `RuntimeId`,
`RuntimeEpochVerified`, `ReadOnlyGuestQuery` and `Data`. Failures write structured
`Success: false`, HRESULT and error information to a validated report file. If the
report itself cannot be validated/written, a structured error is emitted to
standard error. A zero exit code means the report succeeded; guest capabilities
inside the data remain observations, not proof of a GPU workload or completed
shutdown. No guest mutation or host power command is issued by this entry point.

## Read-only Plan9 mount status

`NanaBox.exe --query-guest C:\Example\machine.7b plan9 C:\Example\plan9.json`

This selects the existing authenticated Plan9 component's `Plan9Shares/Query`
operation. It reports mount state and configured share metadata without issuing
Mount or Unmount requests. The same protected worker-configuration, report ACL,
owner-process and before/after runtime-epoch checks apply. Use the selected
service's protected worker snapshot, not an unrelated source configuration.
`Mounted` is produced by the guest's mount/source/identity checks; exposed GPU
library paths alone are not mount-readiness proof. An absent or incompatible
Plan9 component produces an error, not an assumed healthy mount.