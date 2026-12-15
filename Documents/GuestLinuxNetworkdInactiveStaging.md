# Stage an initial IPv4 candidate without installing it

An already-authorized guest root administrator can use
`nanabox-guest-tool --stage-networkd-ipv4-draft` with one bounded JSON
object on standard input. The command is not implemented in the guest RPC.
It takes `Action: "StageInitialProfile"` and `Settings` matching the
existing typed initial-draft request (exact MAC/index, current
ExpectedPreparationRevision, SystemdNetworkd/Persistent/InitialDraft,
and typed DHCP or static fields). A readiness revision may be obtained
from the existing authenticated initial preparation inspection. No
caller-supplied directory, filename, or profile content is accepted.

This first-time creation is intentionally inactive. The root-private
staging directory `/var/lib/nanabox-networkd-staging` must already exist.
The command opens each fixed ancestor without following symlinks and
rejects unprotected ownership. It verifies the selected Ethernet link
and absent live candidate using the original read-only preparation
operation, then atomically creates a fresh
`05-hcsbox-ipv4-<mac>.network.draft` in the staging directory. It will not
replace an existing draft. It reads the exact file back and checks the
same link evidence again. If verification fails after publication, the
response reports failure and the inert draft may remain for inspection.

A successful response confirms only the inactive file. The suffix is
not a networkd configuration suffix. No file in a networkd search
path is installed or modified. No manager is started, reloaded,
reconfigured or taken over; no restart or activate control is exposed.
Networkd's own unmanaged state does not rule out another manager.
Promotion still requires an independent guest administrator to verify
the current target, other managers, profile precedence and rollback.
No installation or activation is authorized by the staging result.

The synthetic fixture uses the actual typed preparation logic with an
injected link report and private temporary directories. No privileged
command or live networking is part of that fixture.
