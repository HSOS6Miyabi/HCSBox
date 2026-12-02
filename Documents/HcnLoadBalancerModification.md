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

Guided submissions carry the inspected writable settings as `ExpectedSettings`.
Immediately before modification, the backend compares them with fresh writable
properties under NanaBox's existing host-network mutation mutex. A mismatch
requires another Inspect. This prevents overwriting changes made through
NanaBox since inspection; HCN has no conditional update in this interface, so
external tools can still race the final native call.

Owned LB and endpoint registration checks remain mandatory. Successful modify
is followed by a properties query. Actual properties are displayed and refill
the form. If querying fails after modify succeeds, the result records
`Applied: true`, `ReadbackSucceeded: false` and `ReadbackError`; the UI clears
the previous editing baseline and requires a fresh Inspect, without retrying.

`Tests/HcnLoadBalancerSettings.Tests.cpp` tests only the production pure JSON
helpers. It does not call HCN, query the host, or create networking resources.
