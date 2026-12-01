# Native whole-disk passthrough preflight

Native `ScsiDeviceType::PhysicalDevice` generates the HCS `PassThru` attachment.
Before granting VM access, the runtime opens the selected device for attribute
queries, verifies its disk device type and whole-device partition number, and
requires the `DISK_ATTRIBUTE_OFFLINE` attribute. Failed or truncated queries and
online disks are rejected. The preflight performs no dismount, filesystem lock,
format, attribute update or automatic host-disk preparation.

This is an admission preflight, not a lifetime lock or persistent device identity.
The host/HCS must still admit the attachment, and a disk number can change across
reboots or device removal. Reconfirm the selected disk before use; persistent
identity selection and hot-plug/race qualification remain separate work. The
existing VMMS physical-disk flow has its own identity validation. No real physical
disk was opened or assigned to validate this source change; the development host
has no spare disk for such a test.

In the 159 change, an MSVC `/W4 /WX` mock test passed for a whole offline disk, a non-disk device type, a partition, an online disk, truncated and mismatched-version attribute responses, and failures from both IOCTL calls. `ConfigurationManager.cpp` was compiled as the only selected C++ translation unit. The test substituted the Win32 calls and used only an event handle; no physical disk was opened. Persistent device identity, hot-plug races and real host admission remain unverified.

References: [disk attributes](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-get_disk_attributes),
[device numbers](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-storage_device_number).
