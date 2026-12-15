# Configure a native Linux kernel boot

In settings for a new or stopped VM, select **Linux** as the guest OS. In
**Firmware**, select **Boot a Linux kernel directly instead of UEFI**. Browse
for an extracted Linux kernel, optionally choose its initial RAM disk, and
enter any kernel arguments. The files must use absolute paths on local drives.
Save the VM configuration and start the VM separately.

The selection uses the typed configuration version 9 fields. It does not
turn off Secure Boot or the UEFI serial console on your behalf. Turn off those
two options before selecting Linux direct boot. The editor rejects conflicting
expert firmware settings and does not edit them. Saving the direct mode replaces
an explicit UEFI SCSI boot target; save a copy of the old configuration if
you need to retain that target. Unchecking direct mode removes the typed
kernel settings without creating a new explicit UEFI target or modifying
existing expert settings.

The settings page validates the input format. It neither opens the boot files
as administrator nor creates a VM. Run the existing `--check-config` command
against the saved configuration to validate native boot inputs and the
applicable local file checks. A successful configuration check is not a guest
boot or proof that the host HCS version can boot a particular kernel.
