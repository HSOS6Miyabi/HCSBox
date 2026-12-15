# Native UEFI SCSI boot selection

Set `UefiScsiBoot` in a version 9 HCSBox `.7b` file to select one explicit
SCSI slot for UEFI to try on cold creation. It is not an ordered list and
does not use Hyper-V Manager / VMMS. The controller must already exist,
and its exact controller and location must also be set on the virtual disk
or mounted ISO. A DVD with no ISO, a physical disk, implicit slot assignment,
a duplicate controller or slot, and a nonzero location are rejected.

Example property under `NanaBox`:

```json
"UefiScsiBoot": {
  "ControllerId": "59359ea4-c529-43d8-864f-b8cc05bef6a6",
  "Location": 0,
  "StopOnBootFailure": true
}
```

Use your controller's GUID, not its display name. For example, the matching
`ScsiDevices` entry has that `ControllerId`, `Location: 0`, a nonempty
`Path`, and `Type: "VirtualDisk"` or `Type: "VirtualImage"`.
The override follows the specified slot and its current backing, not the
order of entries in the configuration file. It is mutually exclusive with
typed Linux Direct Boot and with expert UEFI, firmware, or direct boot
settings. Remove the property's object to return to ordinary firmware behavior.

HCS receives the literal SCSI controller dictionary key in `BootThis.DevicePath`
and `DiskNumber: 0`. This is the only mapping demonstrated by the
[Microsoft HCS example](https://github.com/MicrosoftDocs/Virtualization-Documentation/blob/main/virtualization/api/hcs/Reference/Tutorial.md).
The entry fields require HCS schema 2.1. Explicit `StopOnBootFailure` (including
`false`) raises the minor version to 2.2, and Secure Boot's template setting
requires 2.3. See the [HCS UEFI schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#uefi).

`--check-config` reports the configured controller and location without
opening the backing image or proving the host can boot it. Shut down and cold
start to apply changes. The installed HCS and guest media decide actual
bootability; a mounted ISO in particular still needs a real UEFI boot test.
