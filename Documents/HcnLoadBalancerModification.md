# HCN load balancer modification

`HcnModifyLoadBalancer` accepts the `HostComputeLoadBalancer` settings object.
Do not replace this with the endpoint modify envelope from the older scenarios
sample. The current API reference links its Settings argument to the load
balancer schema; Microsoft's hcsshim `Update` serializes that object directly,
calls the native modify API, and queries the resulting properties.

Sources:

- https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcnmodifyloadbalancer
- https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema#hostcomputeloadbalancer
- https://github.com/microsoft/hcsshim/blob/main/hcn/hcnloadbalancer.go
- https://github.com/microsoft/hcsshim/blob/main/hcn/hcnglobals.go
- https://github.com/microsoft/hcsshim/blob/main/hcn/hcnsupport.go

Modification requires HNS service version 15.4 or newer, following hcsshim's
`ModifyLoadbalancerVersion`. The capability query uses the same read-only
`vmcompute!HNSCall("GET", "/globals/version", "", ...)` request and validates the
response envelope. An unavailable export, failed query, malformed response or
older service version rejects modification. Windows build numbers and the
presence of `HcnModifyLoadBalancer` alone are insufficient. Inspect remains
available and reports the capability or query error.

Before a guided modification, Inspect fills the first IPv4 frontend and TCP/UDP
mapping, refreshes the managed endpoint choices and selects the current members.
The submitted settings preserve subsequent VIPs/mappings, SourceVIP, LB flags,
mapping flags/distribution, and schema version. The selected endpoint list
replaces membership. A missing managed member or unsupported first mapping
prevents guided editing. Expert mode can edit the complete writable object.
The confirmation explains replacement semantics.

Both guided and expert edits require a fresh **Inspect**. A single attempt
takes the snapshot before the form resets. Canceling, changing selection or
using manual Refresh also consumes it. The inspected `ExpectedSettings` include
the writable fields, canonical target GUID and the provider's `Owner` and
`Version` when present. These identity fields are not sent as native settings.
Older requests without this snapshot must inspect again.

A live notification triggers a background inventory read and, when an edit
is active, a fresh inspection of that load balancer. An unchanged inspection
preserves the draft, including when notifications repeat. A failed or changed
inspection invalidates the edit; no notification can authorize a write.
Without callback support, use manual Refresh and Inspect.

Under the host-network mutation mutex, each requested endpoint must be
distinct, registered and freshly queried with its exact GUID and the
`NanaBox.ResourceManager` owner assigned at creation. The backend rechecks
the load balancer registration and compares the snapshot on the very handle
passed to `HcnModifyLoadBalancer`. Health and telemetry alone do not invalidate
an edit. This is still optimistic concurrency: HCN provides no conditional
update here. The registration proves a kind and GUID, not a unique incarnation
if an external client reuses all observed identity and settings.

After successful modification the backend queries by GUID again. An unavailable
query, lost registration or changed identity returns `Applied: true`,
`ReadbackSucceeded: false` and `ReadbackError`, without publishing unverified
properties or replaying the change. Verified properties refill the form.
`RequestedSettingsReadback.Status` separately reports `Matches`, `Differs`
or `Unavailable` for explicitly supplied fields. Backend GUID case and braces
are normalized; list order and mapping objects are compared as returned.
No status establishes actual traffic delivery. Inspect again before another edit.

`Tests/HcnLoadBalancerSettings.Tests.cpp` covers the production JSON helpers and
edit lifecycle without HCN. The mock-only portion of `Tests/SettingsUI.ps1`
also exercises guided Inspect → Modify and checks the resulting port and
membership. Neither is native host acceptance.
