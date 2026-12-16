# HCN typed resource modification

Inspect the managed resource first. Select expert editing, a modification resource, and an operation. Changing the resource choice loads a settings template. Fill the template, then choose Modify. The editor submits the inspected full properties automatically. Changing selection, refreshing, or submitting a modification consumes that baseline; inspect again before another modification. Creation continues to use normal resource properties.

| Kind / resource | Supported operation | Minimum host | Settings shape |
| --- | --- | --- | --- |
| Network / DNS | Update | Windows build 17763, schema 2.0 | DNS fields Domain, Search[], ServerList[], Options[] |
| Network / Extension | Update | Windows build 17763, schema 2.0 | Id (GUID), IsEnabled (boolean) |
| Network / Subnet | Add, Remove, Update | Windows build 19041, schema 2.6 | Subnets[] |
| Network / IPSubnet | Add, Remove, Update | Windows build 19041, schema 2.6 | SubnetId (GUID), IpSubnets[] |
| Network or Endpoint / Policy | Add, Remove, Update | Windows build 17763 | Policies[] |
| Endpoint / Port | Read-only | Ownership capability unavailable | VmEndpointRequest: PortId, VirtualNicName, VirtualMachineId |

Policy modifications validate the target-specific HCN policy type and the `Type`/`Settings` object shape before the native call. Empty and duplicate policy requests are refused. Endpoint VLAN and encapsulation overhead values are range-checked. Endpoint policy types introduced in schema 2.1–2.5 require build 19041 as the conservative published schema 2.6 floor. Iov and TierAcl remain unavailable until a positive capability check exists. Physical uplink binding and interface constraints remain unavailable without independent provenance and recovery. Other policy-specific settings are still checked by HCN; a valid envelope is not a guarantee that the host accepts them.

This is an intentionally narrow allow matrix, not a claim that every verb accepted by HCN is implemented. Refresh is rejected. Unknown fields and read-only subnet identity metadata are rejected. Subnet settings support IPv4 network prefixes, VLAN/VSID policies, routes, and IP subnets. IPv6 addresses and prefixes are not enabled in this editor. Subnet Flags first appear at schema 2.7 and are rejected by this schema 2.6 path. IPSubnet Flags are bounded to documented bits. Nested schema versions above 2.6 are rejected.

Network mutation still requires the existing persistent ID/name/type provenance record. A NanaBox-looking name is not ownership proof; foreign networks remain read-only. Endpoint registration proves only endpoint origin: it does not prove ownership of an arbitrary VM or switch port. Accordingly, typed Endpoint Port requests are validated but refused before the native call until independent VM/port provenance exists. Remote endpoints and namespace membership cannot be used to take over foreign VM ports. No arbitrary VirtualMachineId is authorized by user-supplied JSON.

Full ExpectedProperties equality is checked immediately before native modification under the existing NanaBox host-network mutation lock. It is optimistic concurrency, not an OS-atomic transaction with other HCN clients. A successful native modification returns Applied=true. If the subsequent property query fails, ReadbackSucceeded=false and an error are returned without retrying the mutation. Inspect before retrying. HCN can still reject a structurally valid request based on live state or provider support.

## Unsupported host ledger

- Hosts below build 17763: schema 2.0 resource modification is refused.
- Hosts from build 17763 through 19040: DNS, Extension, and Policy are available; Subnet/IPSubnet refuse with the schema 2.6 requirement.
- Version observation failure: all typed mutation is refused, rather than trusting a caller-provided schema version.
- Endpoint Port: unavailable on all hosts until independently persisted VM and port provenance is implemented.
- SDNRoute modification: unchanged E_NOTIMPL. Delete/recreate remains the documented route; no guessed modify envelope is introduced.

## Primary contracts

- [Microsoft HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema): NetworkResourceType, EndpointResourceType, DNS, Extension, SubnetNetworkRequest, IPSubnetNetworkRequest, VmEndpointRequest, and schema version map.
- [Microsoft hcsshim network implementation](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnnetwork.go): ModifyNetworkSettingRequest resource/request/settings envelope and native apply sequence.
- [Microsoft hcsshim endpoint implementation](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnendpoint.go): ModifyEndpointSettingRequest and VmEndpointRequest.

The OS-free HcnResourceModification::Build seam validates the allow matrix, typed settings, host version and exact baseline. Execute injects query/apply effects, allowing offline verification of no native effect on validation failures, one apply on success, and explicit readback failure after apply. The independent helper fixture passed 57 checks and source wiring passed 13 checks. Those results use injected effects, not real HCN/network mutation. No successful end-to-end host acceptance is claimed; the current full-package candidate remains pending.

Before applying a typed Network or Endpoint edit, the selected GUID must match
the queried GUID and the query must still satisfy the persistent ownership
record. The same checks are repeated after apply. Readback must preserve the
resource name and effective network mode, or the endpoint's network GUID and
local/remote classification. A missing or changed identity after a successful
native call reports `Applied=true` and `ReadbackSucceeded=false`, without
returning the mismatched properties or replaying the modification. This is an
identity witness, not proof that every requested policy value took effect.

### Exact DNS configuration readback

For an owned Network / DNS / Update request, the existing result view now also shows
`RequestedSettingsReadback`. After the same identity-verified native readback, it
compares the explicitly supplied `Domain`, `Search`, `ServerList`, and `Options`
values against the native network's `Dns` object. The result distinguishes
`Matches`, `Differs`, `Unavailable`, and `NoExplicitFields` and lists the
per-field status without duplicating resolver values already visible in the
owned properties. List order and string values are compared exactly. An omitted
or malformed provider field is unavailable, not proof that an explicit empty value
was applied; unrequested fields are not evaluated. This is a host configuration
snapshot, not a claim about guest DNS, resolver behavior, or reachability. A
mismatch does not roll back or retry an already successful native call.
