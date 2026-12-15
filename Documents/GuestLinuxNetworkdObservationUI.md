# Read the Linux networkd observation in Settings

After a guest administrator has separately applied a reload or reboot, query
the interface and choose **Inspect networkd profile** again. For the selected
managed profile, Settings can show which observed IPv4 components differ, or
that the static address/prefix, default-route and DNS state match. A positive
DHCP report shows only that networkd observed a DHCPv4-derived address. It
does not prove lease health, routing, DNS resolution or connectivity.

If the guest does not provide a consistent observation, Settings reports the
live state as unverified. The observation is tied to the current inspection;
a new target, query or save clears it. **Save for next reload** never implies
live verification and does not trigger inspection or reload automatically.
