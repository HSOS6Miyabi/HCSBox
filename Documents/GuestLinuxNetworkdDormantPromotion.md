# Promote an inactive networkd draft without requesting activation

The Linux guest tool's separate root-local
`--promote-networkd-ipv4-draft` command can install the exact previously
staged canonical profile while the target Ethernet link is dormant. It
does not start or reload networkd, bring an interface up, or issue any
network configuration command. It is not reachable from Guest Tool RPC.

Supply a single JSON object on stdin with Action="PromoteInitialProfile",
Settings (the same typed PrepareInitialProfile request used to produce
the staged file, including its current preparation revision),
OtherManagersExcluded=true and ReloadCoordinationHeld=true. The last two
fields are explicit local administrator responsibilities, not verified
claims that the host makes about other managers or concurrent reloads.
If those conditions cannot be independently established, do not promote.
No input paths, free-form configuration, or arbitrary commands are accepted.

Both existing directories are fixed: a private protected draft directory
at /var/lib/nanabox-networkd-staging and the protected profile directory
/etc/systemd/network. The command validates exact path and directory identity,
rejects aliases, links and conflicts, and uses the deterministic MAC filename
with atomic no-replace. Before and after, networkd must still identify the
same Ethernet link as unmanaged/off, with no selected profile or conflicting
master/drop-ins. The kernel must show the same MAC/interface index/name, an
administratively down link with no IPv4 or IPv6 address, and no IPv4 or IPv6
routes on that link. Complete dual-stack guest inventory is cross-checked
with a named kernel address dump that must explicitly identify the one
selected link with an empty address list and down flags. Both scoped
route queries must report valid empty lists. All three operations are
read-only and require the fixed /usr/sbin/ip executable; missing or malformed
data is not treated as absence.

Success confirms the installed file only. The next independently initiated
manager reload or boot may take the file into account. There is no cross-manager
lock, and this command does not verify future activation or routing. If the
post-publication checks fail, it never removes the destination. The actual
descriptor kept across the no-replace rename witnesses device/inode, and
the pathname must point to that same inode before and after the byte and
link checks. Byte-identical replacement is not success or permission to
delete. An uncertain result keeps the original device/inode witness for
manual comparison and requires local inspection before reload. If the
command or guest stops abruptly, it does not replay or automatically claim
success; an existing file blocks retry. Uncertain failed creation can also
leave a hidden staging file for operator inspection. The original
inactive draft remains available for local comparison.

Tests use disposable directories and injected manager/kernel evidence; no
privileged command, actual interface, or manager reload is part of the tests.
