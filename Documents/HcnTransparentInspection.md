# Read-only Transparent network inspection

The existing HCN Network Inspect request reports a `TransparentInspection`
section without creating a network, binding a NIC, restarting anything, or
changing DHCP. It reports the observed effective HCN network mode and, only
for an existing Transparent network, any `NetAdapterName.NetworkAdapterName`
and the count of `InterfaceConstraint` entries. These are policy hints, not
stable physical identities; even a single reported name may have been
renamed, rebound, or inherited. Several competing policy entries remain
ambiguous, and malformed or missing policy data does not prove a binding
absent. Owning the HCN object does not establish ownership of its uplink.

A read-only HCN result cannot witness external DHCP. Guided creation stays
disabled. Before enabling guided Transparent creation, the host must be able
to prove the selected physical adapter's identity and restore affected
host addresses and routes after a failed mutation. This is separate from a
guest successfully obtaining a lease from the external DHCP service.

[Microsoft HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema)
documents the Transparent mode and NetAdapterName policy. Offline fixtures
exercise the reported-policy and malformed-input cases; no hardware or
DHCP validation is implied.
