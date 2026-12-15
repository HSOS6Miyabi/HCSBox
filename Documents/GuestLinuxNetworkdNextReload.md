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

## Observe after independently authorized reload or reboot

Run the same typed `InspectPersistent` request again, bound to the current
running owner instance as usual. Its additive `ObservedIPv4` result compares
the selected link's read-only systemd-networkd Describe output with the
currently saved canonical profile. `StaticMatchesNetworkdObservation` means
one configured non-tentative static IPv4 address/prefix, the expected
main-table default route and exactly the expected ordered IPv4 DNS list were
observed. Component evidence identifies mismatches. Missing lists are
unverified, not evidence of absence; malformed, cross-link, or unsupported
data produces `Unavailable`. `DhcpAddressObserved` is positive evidence of
one configured, non-tentative DHCPv4-derived address, not proof that a DHCP
server is reachable, that the lease remains healthy, or that DNS/routing works.

The observation covers the selected networkd link only. It does not look up
other interfaces, prove kernel policy-route selection, probe a gateway, or
make a DNS query. `RuntimeChanged=false` remains explicit. It is a protocol
result, not a new host UI or CLI feature. The existing save response continues
to say effective state is unverified immediately after saving.

[networkctl documentation](https://www.freedesktop.org/software/systemd/man/latest/networkctl.html)
says link reconfiguration does not load changed files, and a normal reload
can reconfigure all links whose configuration files changed. The newer
`reload --no-reconfigure` still reloads the manager's configuration globally;
neither is used here. [networkd's Describe implementation](https://github.com/systemd/systemd/blob/main/src/network/networkd-json.c)
defines the address, route and DNS observations. This path was verified with
mock manager data; no live adapter was configured or inspected for this change.

## Setup readiness for an existing guest link

When the exact authenticated link does not have an eligible profile,
`InspectPersistent` can return `SetupReadiness` instead of a usable revision.
It reports the networkd administrative state and whether the fixed candidate
profile is missing, unsafe/foreign, noncanonical or canonically owned. The
reason distinguishes a foreign profile chosen by networkd, an existing owned
file not selected, missing support to verify rule overrides, existing drop-ins,
or changing/mismatched identity. HCSBox displays the reason and leaves Save
disabled. A readiness result never contains a revision, cannot be reused as
an authorization, and explicitly reports `ProvisioningAvailable=false`.

In particular, networkd reporting a link as unmanaged proves only that
**networkd** does not manage it. It does not exclude another manager or manual
configuration. The guest administrator must establish physical/link ownership
and arrange provisioning independently. HCSBox will not seed or adopt the
profile, bootstrap a missing directory, reload networkd or activate IPv4 in
this state. Inspection and refusal do not mutate the candidate file.

## Prepare an initial profile draft without installing it

For a first-use link, the Settings IPv4 section can offer **Render initial
profile draft** even while **Save for next reload** remains disabled. The
owner-authenticated guest must first verify the exact selected MAC, interface
index, name and networkd Ethernet type, observe no selected file and
`unmanaged` in networkd, and confirm that the fixed candidate file is absent
in the protected configuration directory. A missing directory, a bridge/bond
member, a selected foreign file, a stale identity or an existing candidate
does not qualify. Networkd's unmanaged state cannot rule out another network
manager or manual configuration.

`InspectPersistent` can return a separate `InitialPreparation.Revision`
without an editable profile revision. `PrepareInitialProfile` uses this
value as ExpectedPreparationRevision with Backend="SystemdNetworkd",
Persistence="Persistent", and Timing="InitialDraft", plus the exact MAC/index
and typed DHCP or static settings. This revision cannot be used for Save.
The guest rechecks eligibility and renders a fixed
`05-hcsbox-ipv4-<normalized-mac>.network` filename and canonical bytes; the
host compares them with the exact typed values before showing selectable,
read-only content. No file or directory is created, no manager is started
or reloaded, and no live configuration is changed.

The candidate uses the existing canonical MAC match so a trusted
administrator can install it independently after verifying link uniqueness,
ownership by any other manager, and the effect of networkd's matching
rules. It is not permission or evidence that installation or activation is
safe. It does not auto-adopt, persist or activate a link. The product still
requires an existing exact selected owned profile for Save, and read-only
inspection after a separately authorized reload for observed effective IPv4.
The draft path was verified with temporary files and simulated link evidence;
no native Windows UI or live guest activation was exercised here.
