# Save Linux guest IPv4 for the next networkd reload

In the selected managed VM's Guest Tool IPv4 settings:

1. Enter the actual guest MAC and choose **Query guest IPv4**.
2. In **Linux networkd · Next reload only**, choose **Inspect networkd profile**.
3. After the existing profile is verified, explicitly choose DHCP or enter the
   static profile values. The editor does not copy live IPv4 settings.
4. Confirm the potential connectivity impact and choose **Save for next reload**.

The workflow requires a compatible Linux Guest Tool and an existing canonical
HCSBox-owned profile selected by networkd for that exact interface. There is
no create, adopt or bootstrap action. A late or ambiguous save receipt is not
retried automatically; inspect again before retrying. A confirmed save updates
the file only. It does not reload networkd, change the live interface or verify
what will become effective. Apply a later reload separately during authorized
guest maintenance.

**Apply inside guest** remains a separate, immediate operation using its
original capabilities. Selecting DHCP in the next-reload editor cannot enable
the immediate Linux DHCP operation.

## Copy an initial draft

If inspection reports an unmanaged Ethernet interface, choose DHCP or static
settings, choose **Render initial profile draft**, then select **Copy draft to
clipboard**. This copies the verified profile text, without adding the filename
or applying it. The app excludes the copy from Windows clipboard history and
sync. A changed interface or edit clears the preview; render again before
copying. A guest administrator must independently verify other network managers
and installation prerequisites. Copying does not save a file, activate the
profile, or change the guest.

For reference, the canonical DHCP profile for the **example** MAC
`02:11:22:33:44:55` has the basename
`05-hcsbox-ipv4-021122334455.network`. Its exact lines are:

```ini
# HCSBox Guest Tool managed IPv4; version=1; mac=021122334455
[Match]
MACAddress=02:11:22:33:44:55

[Network]
DHCP=ipv4
```

This is the required format for a separately provisioned, root-owned file;
the example is not an instruction to install it or a way to claim an
existing administrator profile. The app still requires networkd to report
that exact selected file and an explicitly empty drop-in list.
