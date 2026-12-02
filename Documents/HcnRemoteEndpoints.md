# Local and remote HCN endpoints

HCN endpoint inventory and inspection classify an endpoint using the numeric `Flags` value: bit 1 is `RemoteEndpoint`; an absent flag value is the native default, local. Malformed flags produce an unknown classification. Classification describes location and does not establish NanaBox ownership.

To create an endpoint, choose **Local endpoint on this host** or **Remote endpoint representing another host**. This independent choice remains visible in expert mode. For guided remote creation, select a managed parent network and enter the remote endpoint IPv4 and unicast MAC addresses. The guided address requirement is a NanaBox form constraint, not a claim that HCN requires those exact fields for every remote endpoint configuration. Expert native settings remain available for other supported address configurations, but cannot turn a local selection into a remote endpoint using Flags.

Remote creation adds the documented bit to other supplied flags and uses schema 2.0. Admission requires a trusted host build of at least 17763 (Windows 10 1809 / Windows Server 2019) and required native endpoint exports. This only proves the API prerequisites: HCN and the network controller still decide whether the selected network and endpoint settings are accepted. No automatic conversion from remote to local is attempted.

Creation retains the existing persistent GUID/Kind ownership registration. After creation is recorded, the actual properties are read back and location verification is reported separately. A readback failure or location mismatch does not imply creation was undone; inspect the recorded endpoint before retrying to avoid creating a duplicate.

Existing endpoint location is read-only in this workflow. Endpoint Policy modification retains the current exact-property comparison and post-apply readback. Endpoint Port modification retains the existing refusal where independent VM and switch-port ownership is unavailable. This change introduces no remote-only namespace prohibition: the established owned-endpoint namespace Add/Remove path remains unchanged, and native HCN reports unsupported combinations through its HRESULT. The generic invalid-remote-operation error is not interpreted as a blanket namespace prohibition. Direct creation still rejects caller-supplied namespace associations.

## Primary references

- [Microsoft HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema): EndpointFlags.RemoteEndpoint and HostComputeEndpoint are present in schema 2.0.
- [Microsoft HcnCreateEndpoint API](https://learn.microsoft.com/en-us/virtualization/api/hcn/reference/hcncreateendpoint): endpoint creation uses a network handle and JSON settings; supported from Windows 10 1809 and Windows Server 2019.
- [Microsoft hcsshim endpoint source](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnendpoint.go): numeric RemoteEndpoint bit is 1, Policy/Port request types, read-only creation namespace association and separate namespace operations.
- [Microsoft hcsshim network source](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnnetwork.go): remote creation sets the remote flag and uses the same endpoint creation API.
