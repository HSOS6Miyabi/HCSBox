# Linux networkd IPv4: save an existing owned profile for the next reload

This authenticated Guest Tool operation edits only an **existing, canonical,
HCSBox-owned** .network file that systemd-networkd reports as selected for the
exact guest MAC, interface index and name. It does not bootstrap, create, seed,
adopt or activate a profile. An eligible link must have been provisioned
separately by a trusted guest administrator or an existing managed provisioning
workflow using the exact canonical format emitted by
`GuestTool/LinuxNetworkdIPv4Transaction.h`. An ordinary installed Linux guest
with a distribution or administrator profile is not eligible, even when
systemd-networkd controls the interface. There is no product initial
provisioning workflow in this change.

The protected guest path is fixed to
`/etc/systemd/network/05-hcsbox-ipv4-<normalized-mac>.network`. Trusted
directory components and the selected file cannot be symlinks or writable by
unprivileged users. Custom file contents, other profiles, policy drop-ins,
reused identities and stale revisions are rejected. The probe uses only the
selected systemd-networkd link's read-only D-Bus Describe method, without
activating the service. Older networkd versions that do not report empty
drop-ins explicitly are not eligible. No fallback guesses manager ownership.

The next-reload operation saves and verifies the exact file, or attempts a
checked restoration. It does not run a reload, reconfigure the link, acquire a
DHCP lease or verify effective addressing. The result explicitly reports
`RuntimeChanged=false` and `EffectiveConfigurationVerified=false`. Apply
the profile separately during authorized guest maintenance or reboot.
There is no cross-process-crash rollback promise. Other guest root processes
are outside the Guest Tool file-transaction lock.

## Existing typed client path

The [Settings controls](GuestLinuxNetworkdSettingsUI.md) use the existing
owner-bound client. No public CLI switch is added. An internal client can
use the existing `CreateGuestIPv4Operations(registeredVmPath)` binding from
`NanaBox/GuestIPv4View.h`. It uses the owner-authorized managed runtime
identity, checks that the running instance remains exact and carries a typed
`GuestNetworkIPv4` request through the original runtime-control path.

1. Call `ops("Query", {{"AdapterMac", mac}})` using a lowercase, 12-digit
   unicast MAC. Record Linux `InterfaceIndex` from this response.
2. Call `ops("InspectPersistent", {{"AdapterMac",mac},{"InterfaceIndex",idx}})`.
   Keep the returned `Revision`; a denied or unavailable inspection does not
   authorize saving.
3. Call `ops("SaveForNextReload", settings)`. The DHCP example has exactly
   these seven settings: AdapterMac, InterfaceIndex, ExpectedRevision,
   Backend="SystemdNetworkd", Persistence="Persistent",
   Timing="NextReload", Mode="Dhcp". For Mode="Static" add Address,
   PrefixLength, Gateway (empty if none), and DnsServers (an array).
   An ambiguous transport failure must be followed by inspection, not replay.

The corresponding guest resource is `GuestNetworkIPv4Persistent`, request
types `Inspect` and `SaveForNextReload`, version 1, authenticated parent
socket on the core guest service only. The original Query/Update methods
and AllowNonPersistent retain their current behavior. The downloadable or
mounted baseline guest accepted earlier does not have this new capability.

The C++17 fixtures exercise temporary owned-file replacement, readback,
restoration, and mock manager/identity/authorization failures. The actual
Linux Guest Tool was built; no live manager reload, eligible-networkd guest
protocol test or GUI interaction was performed. The isolated tests do not
prove a live guest will select or apply any profile.
