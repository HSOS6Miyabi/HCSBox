# Internal WinNAT and DHCP management

## Implementation status

The current working tree includes a guided settings page, typed IPv4/scope
validation, an elevated WinNAT backend, and a user-mode DHCP worker supervised
by the NanaBox runtime service. The complete application compiled in Native197;
isolated real-network acceptance is still pending. The existing
HCN ICS editor is a separate feature.

The manager creates a new dedicated Internal switch and host vNIC. It refuses
existing WinNAT instances, Default Switch, ICS/HCN networks and overlapping host
addresses/routes. It never adopts an existing network merely by its name or
subnet. One native NAT prefix and one approved DHCP scope are supported per host.
The Windows Server DHCP role is not required.

## Guided configuration

The settings navigation contains a WinNAT and DHCP child page under host network
management. Creation uses a canonical RFC1918 network, prefix, gateway, DHCP
pool, DNS servers and lease duration. Structured optional rows configure excluded
pool ranges, MAC reservations and TCP/UDP port forwarding. Validation rejects
out-of-range, exhausted pools, invalid ports and duplicate entries.

Creating the network does not authorize DHCP. Authorize DHCP is a separate
confirmed operation. Stop DHCP revokes approval; deletion is available only after
the runtime service has stopped and joined the worker and acknowledged
`DhcpStopped`. Confirmations bind to the inspected network ID and revision;
the backend repeats revision checks before authorizing, revoking or deleting.
Inspection may also supply an expected revision, while service inspection can
request a fresh observation by ID alone.

The public management actions are `HostNatDhcpCapabilities`, `HostNatDhcpList`,
`HostNatDhcpInspect`, `HostNatDhcpCreate`, `HostNatDhcpAuthorize`,
`HostNatDhcpRevoke`, and `HostNatDhcpDelete`. Mutations use the existing protected
host-network mutex. The backend validates effective switch/interface/gateway,
NAT prefix and every owned static mapping rather than trusting caller JSON.

## Service and ownership boundaries

Approval records are protected machine state, not per-user preferences. The
service derives its binding from that state, checks owner/ACLs and real interface
identity, and rechecks approval before binding and handling traffic. The UDP
worker uses interface-scoped receive/send metadata, an exclusive port binding,
ARP conflict checks and persistent leases written before replies. It does not
serve arbitrary host interfaces supplied by a caller.

Lease identity uses the owned network, interface GUID and canonical settings;
approval revision is a live authorization fence. Normal revoke/authorize and
service restart can retain leases for the same configuration. Changed scope or
interface identity retains the old ledger and refuses implicit migration.
Worker failures are exposed as `DhcpFaulted`; the same failed approval generation
is not continuously restarted. Uncertain creation/rollback preserves its recovery
record. Foreign mappings or changed resource identities prevent destructive
cleanup.

Updating an existing scope, adopting an existing external NAT, multiple active
DHCP scopes, DHCPv6, relay operation and arbitrary lease migration are not
implemented. A failed/uncertain setup is not automatically discarded.

## Verification

Independent pure fixtures exercised the actual settings parser and DHCP packet
handler, including malformed/truncated packets, lease conflicts, expiry,
reservations, exclusions and pool exhaustion; no failures remained. The UDP
worker compiled with MSVC `/W4 /WX` and passed 18 static checks. The lifecycle
compiled separately and passed 12 static checks; its final diagnostic-write retry
change has separate review. The UI header passed a standalone syntax check.

These results did not start a service, bind UDP 67, mutate a host interface,
create a switch/NAT, or verify actual DHCP traffic. An isolated real-network
gate must verify creation, effective settings, packets/leases, revoke/join,
restart recovery and exact-owned-resource deletion. Never use a shared or
production network as the disposable test target.

See Microsoft's [NAT setup guide](https://learn.microsoft.com/windows-server/virtualization/hyper-v/setup-nat-network)
and [static mapping reference](https://learn.microsoft.com/en-us/powershell/module/netnat/add-netnatstaticmapping).
