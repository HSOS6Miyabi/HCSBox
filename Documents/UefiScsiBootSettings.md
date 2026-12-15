# Choose a native UEFI SCSI boot target in Settings

Open a stopped native VM's settings. In **Storage**, assign a virtual disk
or mounted ISO to **LUN 0** of a SCSI controller with a GUID. In **Firmware**,
enable **Choose one UEFI SCSI boot target**, select its controller and LUN,
and optionally choose what to do if boot fails. **Use firmware default**
leaves that option unset; **Do not request a stop** saves explicit false.

The picker shows only eligible slots in the current settings. Ejecting or
moving the selected disk or ISO invalidates the choice but does not select
a different slot. Pick another available target or turn off the override
before saving. The setting applies on the next cold start and does not test
whether the chosen media can boot.

This is one native firmware override, not Hyper-V Manager boot order.
Secure Boot is unchanged. A typed UEFI override cannot coexist with typed
Linux direct boot or overlapping expert boot settings. Turning off the
typed override leaves any expert settings untouched.
