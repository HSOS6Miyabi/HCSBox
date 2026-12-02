# Virtual persistent memory

Base SHA: f360bff016775a7577dec87219a3fe723778a087

`VirtualPMem` is a typed creation setting in configuration version 8. Saving this setting promotes a configuration to version 8; files without it keep the existing version rules. Version 8 still requires the explicit `HcsIdentity` object or `null` discriminator. HCS schema version is negotiated separately from the NanaBox file version.

```json
{
  "Version": 8,
  "HcsIdentity": null,
  "VirtualPMem": {
    "Backing": "Virtual",
    "MaximumCount": 4,
    "MaximumSizeBytes": 536870912,
    "Devices": {
      "0": {
        "HostPath": "Images/layer.vhdx",
        "ReadOnly": true,
        "ImageFormat": "Vhdx"
      },
      "1": {
        "ReadOnly": true,
        "SizeBytes": 1073741824,
        "Mappings": {
          "0": {"HostPath": "Images/mapped-layer.vhd", "ImageFormat": "Vhd1"}
        }
      }
    }
  }
}
```

This is a fragment to add to a complete VM configuration, not a standalone runnable VM. Images must already exist. Relative paths resolve against the configuration directory. The app never creates or formats persistent-memory contents as a side effect of opening settings.

Device IDs are canonical decimal uint8 keys, including 0. Mapping keys are canonical decimal uint64 byte offsets. `MaximumCount` asks HCS to add empty slots up to the requested count; it is not an application-imposed limit on the explicit map IDs. `MaximumSizeBytes` configures the empty-slot capacity (HCS default is 512 MiB). `SizeBytes` and mappings require HCS schema 2.2; `Backing` requires 2.1; basic devices/controller are 2.0. `ImageFormat` is `Vhdx` or `Vhd1`, not a file-extension guess. Omitted controller values preserve HCS defaults.

The editor uses one backing mode per device: an existing `HostPath`, offset `Mappings`, or an empty slot. Image format and read-only state remain explicit. Before launch the app checks that paths identify files, opens them with the required access, validates the declared image container, checks mapped file-byte extents and writable aliases against the VM's other file devices, and keeps identity-pinning handles through HCS creation. This is admission validation, not proof that a guest has mounted or formatted the device.

`Physical` is a documented backing enum and can be stored, but this implementation rejects launch with `ERROR_NOT_SUPPORTED` until physical persistent-memory host resource admission is implemented. Unsupported HCS versions and unavailable hardware remain explicit creation errors. There is no silent fallback or successful mock path.

Changes made while the VM is running are pending until its next creation. Live device and mapping Add/Remove, guest mount coordination, and rollback are backlog items, not implemented runtime actions.
