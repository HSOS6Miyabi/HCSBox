# Switch NAT and DHCP management

## Configuration model

NAT and the DHCP server belong to a host virtual switch. Switch settings contain
NAT/DHCP enable switches, subnet and gateway, pool, lease duration, DNS, excluded
ranges, MAC reservations and port mappings. Saving applies DHCP automatically;
a separate DHCP authorization button is not required.

A VM network adapter exposes only its MAC-specific reserved IPv4 address and an
explicit managed-switch selection. Saving merges that reservation into the
switch configuration while preserving the other settings; clearing it removes
the reservation. A reservation draft applies only to the switch revision and
MAC it was read for. If either changed or the reservation could not be read,
reload switch choices and select the switch again before saving. The guest must use DHCP and retain the configured MAC. This
is different from configuring a static address inside the guest.

The native C++ responder runs in the runtime service; Windows Server DHCP and
third-party DHCP servers are not dependencies. One exclusive UDP/67 socket
serves independently configured switch scopes. Received interface metadata
selects the scope, and replies use that same interface. No socket is opened when
no scope is enabled. Another DHCP server occupying UDP/67 is reported as a
failure rather than silently sharing the port.

Each scope installs an inbound firewall rule for the runtime service and its
selected host interface, allowing UDP destination 67 from source 68 on all
profiles. Address filters allow initial DHCP broadcasts. The manager updates
and removes only its own rule; it does not disable the host firewall. Runtime
installation enables a service SID so the rule follows the service across
version directories.

## Switch and NAT ownership

Create a dedicated Internal switch or explicitly select an existing Internal
switch. An existing switch must already have the configured host gateway and
prefix; registration does not rewrite its addresses. A borrowed switch is not
deleted when its DHCP registration is removed.

Windows WinNAT has a single-internal-prefix constraint. Multiple DHCP scopes do
not imply support for arbitrary multiple WinNAT prefixes. A selected existing
NAT may cover a scope; its prefix is checked, and it remains externally managed.
Borrowed NAT mappings cannot be edited here. Detaching a borrowed NAT does not
disable that NAT for its other users. Creation of a new owned NAT is rejected
when another NAT conflicts with this configuration.

Subnet, prefix and host gateway are immutable after scope registration. Pool,
lease, DNS, exclusions, reservations, enable switches and owned mappings can be
updated with an expected revision. Stale edits fail instead of overwriting a
newer configuration. Resource identifiers and effective configuration are
checked before changing or deleting owned resources; arbitrary names do not
confer ownership.

## Runtime and lease state

Records are machine state under `HKLM\SOFTWARE\NanaBox\HostNatDhcp`; leases live
in the runtime store's `Dhcp/<scope-id>/dhcp-leases.json`. Windows access checks
apply; a separate installer-owner whitelist is not required. Runtime diagnostics
report per-scope startup, running, stopping and fault states.

Configuration revisions reload without restarting the VM or the runtime
service. Leases are written before replies. Changing the pool, exclusions or a
reservation never immediately frees an address that a guest may still use:
incompatible unexpired leases remain quarantined until their original expiry.
Reducing the configured duration does not shorten the server's existing hold.
A renewal ACK still offers the new duration, but the journal keeps the later
of the old expiry and the new expiry: if the ACK is lost, the guest may still
use its original lease ([RFC 2131 §4.4.5](https://www.rfc-editor.org/rfc/rfc2131#section-4.4.5)).
A conflict found by the existing host probe when reoffering a bound address
also keeps the later expiry while quarantining the address. A matching release
can still end an active bound lease. At startup and when reusing in-memory
leases, both paths reject malformed address, expiry, or client identity
fields instead of coercing or truncating them. A rejected lease store is not
replaced with an empty pool.

The portable DHCP protocol fixture checks the shorter ACK and retained journal
expiry independently, serializes the journal to model a restart, and checks
reallocation only after expiry. This does not exercise Winsock, the native
conflict probe, or a live guest renewal.

The service validates the interface GUID/LUID, gateway and scope revision using
native Windows APIs and the machine journal. DHCP startup and packet processing
do not launch PowerShell or query WMI. Switch and NAT inspection belongs to the
management operation; its repeated inventory reads are cached within that action.

## Guest static IP configuration

Each VM network adapter has a collapsed **Guest Tool · IPv4 configuration**
section. Enter the actual guest MAC (including a runtime-assigned MAC), then
choose **Query guest IPv4**. No request is sent simply by opening settings.
The editor enables only operations reported by that guest. **Apply inside guest**
changes the running guest immediately and is separate from saving the VM file
or editing switch DHCP reservations. A changed MAC requires another query; a
changed runtime instance requires reopening settings.

The authenticated Guest Tool resource `GuestNetworkIPv4` provides MAC-targeted
query/update operations. Windows supports persistent DHCP/static IPv4 and DNS.
Linux/DSM currently supports explicitly acknowledged runtime static IPv4 only;
it reports that a network manager or DHCP client may overwrite those changes.
Linux persistent configuration, DHCP-client control and DNS changes are not
claimed. See [Guest Tool documentation](../GuestTool/README.md).

## Verification status

Eight lease-reconfiguration assertions, ten isolated management assertions and
six scoped firewall assertions
passed, including outstanding lease preservation, borrowed resource retention,
revision checks and exact-gateway interface selection. The Guest Tool compiled
and its focused IPv4 validation fixtures passed. Native265's incremental host
build succeeded with stable source hashes; its 24-file deployment package passed
manifest verification. Actual isolated multi-switch DHCP
traffic and production deployment are not yet accepted. These fixtures do not
constitute packet-level acceptance of the new transport. DHCPv6 and DHCP relays
are not implemented.

Preparing a disabled scope on a real host exposed a PowerShell registry-provider
failure in the old ACL-writing path, before switching DHCP or restarting a VM.
The journal now uses native registry open/create and value updates. It does not
rewrite owners/ACLs or recreate existing keys. An isolated real-registry
preservation fixture passed six assertions. The provider boundary also handles
GUIDs returned as strings and treats a NAT with zero static mappings as normal;
three focused provider checks passed. Native267 compiled with stable input
hashes and its 24-file package passed manifest verification. Native265 and
Native266 are superseded for deployment; live DHCP packet acceptance is pending.

Live activation subsequently exposed an interface-index byte-order error:
`IP_ADD_IFLIST` and `IP_DEL_IFLIST` require a host-order interface index, unlike
`IP_UNICAST_IF`. A real UDP socket probe on an ephemeral port confirmed that the
host-order value succeeds and the converted value fails with WSA 10022. The
responder now uses the host-order index and reports operation names and numeric
native errors. Packet-level DHCP acceptance remains pending; a successful socket
probe alone does not establish that guests receive leases.

Native272 live acceptance subsequently completed a real DISCOVER/OFFER/REQUEST/
ACK exchange using the guest's DHCP client with its configuration script replaced
by `/bin/true`. The native journal contained the matching reserved address in
`bound` state with a fresh future expiry. This verified one live scope without
applying guest address, route or DNS changes. The additional scope/NAT interface
migration remains pending.

After the Native274 runtime upgrade the existing scope returned to
`DhcpRunning`, with UDP port 67 owned by the new runtime service. Both
pre-existing WinNAT prefixes remained active. This checks service recovery
after upgrade. The packet exchange above was performed on Native272.
