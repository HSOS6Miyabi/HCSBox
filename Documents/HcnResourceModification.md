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
