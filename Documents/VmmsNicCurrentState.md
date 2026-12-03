# VMMS adapter settings and current state

Select a registered VM, inspect its devices, then select the specific network adapter. NanaBox reads that exact VM and adapter identity before enabling its settings. Loading, unsupported and unreadable states do not supply default protection values.

The protection controls show cluster monitoring (protected network), guest device naming, DHCP guard, router guard and MAC spoofing from the selected adapter. A combined settings operation is enabled only when all values it writes can be read and the host exposes the corresponding command parameters. Missing or unrecognized values remain indeterminate and disabled.

MAC assignment uses an explicit Dynamic/Static choice. Dynamic mode displays the assigned address as read-only and preserves dynamic assignment when applied. Static mode accepts a nonzero unicast MAC address. VLAN is editable only for a verified Untagged or Access mode; 0 means verified untagged, not unknown. Trunk and private VLAN modes remain unavailable in the access editor.

Switching VM or device immediately discards the old snapshot and disables the controls. Late asynchronous replies must match the current selection generation and exact identity. VM-wide inspection results also reject a changed selection. Inspecting again preserves the selected device when it still exists and starts a fresh adapter read.

Before Features, Guard, MAC or VLAN changes are applied, NanaBox re-reads the adapter and compares the content revision used to populate the controls. A changed revision or unavailable group rejects the operation before invoking its setter. Changing the selection while a confirmation is open also rejects the old request. Refresh the intended adapter and review its current values before trying again.

The revision is a SHA256 digest of an ordered state description, including identity, current settings and availability. It is a precondition check, not a native atomic transaction or an ownership credential. A separate external administrator can still change Hyper-V configuration between that comparison and the command; existing native errors and refreshed state remain visible.
