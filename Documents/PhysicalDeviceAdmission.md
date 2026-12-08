# Native whole-disk passthrough preflight

Native `ScsiDeviceType::PhysicalDevice` generates the HCS `PassThru` attachment.
`Path` must name a whole disk as `\\.\PhysicalDriveN`. The number is a current
route, never a stable identity. `PhysicalDiskIdentity` stores the user's explicit
confirmation of a hardware-derived Windows storage device GUID, encoded as
`StorageDeviceGuid:v1:` followed by 32 lowercase hex digits (GUID memory bytes).
Old configurations remain readable; an empty or mismatched identity refuses VM
access until the user confirms the intended disk in settings. Path/type edits
invalidate that confirmation. No identity is inferred from a disk number.

Before granting VM access, the runtime uses
`IOCTL_STORAGE_GET_DEVICE_NUMBER_EX` to verify disk type, whole-device partition
number, the current path's disk number, and a nonzero hardware-derived GUID.
Random GUID flags (missing hardware ID or a detected hardware identity conflict),
unknown flags, failed/truncated queries and unsupported devices are rejected.
Both page-83-derived GUIDs and the storage driver's hardware serial-derived GUIDs
are accepted; synthesized random identities are not. The disk must also report
`DISK_ATTRIBUTE_OFFLINE`. Identity is sampled before and after the attribute query
on the same handle. The original handle remains alive while a new handle to the
path is independently checked immediately before HCS authorization; both are
checked again after it. Identity or state changes abort admission.

The preflight performs no dismount, filesystem lock, format, attribute update or
automatic host-disk preparation. This is an admission check, not a lifetime lock.
`HcsGrantVmAccess` and HCS attachment accept a path rather than the observed handle,
so a removal/replacement after the last observation cannot be made atomic by this
API. A failed post-grant check aborts VM admission but does not prove that an access
grant was never made. No real hardware hot-plug or host admission guarantee is
claimed. Devices with absent, conflicting or driver-unsupported persistent
identity remain unsupported pending hardware qualification. The separate VMMS
physical-disk flow uses the same `StorageDeviceGuid:v1` representation, queried
through a read-only Win32 helper in the PowerShell command process. Its picker
starts without a selection. Before assignment it resolves the confirmed GUID
again and checks both a retained handle and a newly opened route handle. It
requires an already offline, non-boot, non-system disk not assigned to another
VM. It never prepares a host disk automatically. `Add-VMHardDiskDrive` accepts a
disk number rather than the checked handle, so final identity verification and
VMMS assignment are not atomic either.

No real physical disk was opened or assigned to validate this source change; the
development host has no spare disk. Verification must use substituted Win32 calls
and mock handles, with physical hardware qualification recorded separately.
The VMMS helper's extracted PowerShell parsed and its C# type compiled locally;
layout, IOCTL, encoding and UI selection guards were checked. This does not
establish real disk assignment or hot-plug behavior.

References: [disk attributes](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-get_disk_attributes),
[extended device numbers and GUID flags](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-storage_device_number_ex).
