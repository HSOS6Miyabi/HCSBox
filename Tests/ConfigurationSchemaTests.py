import json
import unittest
from pathlib import Path

from jsonschema import Draft7Validator, RefResolver


SCHEMA_PATH = Path(__file__).resolve().parents[1] / "Documents" / "ConfigurationSchema.json"


def vm_config(version=1, **properties):
    configuration = {
        "Type": "VirtualMachine",
        "Version": version,
        "Name": "SchemaTest",
        "GuestType": "Linux",
    }
    if version == 6:
        configuration["HcsIdentity"] = {
            "NamespaceId": "",
            "KernelId": "12345678-1234-1234-1234-123456789abc",
        }
    elif version >= 7:
        configuration["HcsIdentity"] = None
    configuration.update(properties)
    return {"NanaBox": configuration}


class ConfigurationSchemaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with SCHEMA_PATH.open(encoding="utf-8-sig") as schema_file:
            cls.schema = json.load(schema_file)
        with (SCHEMA_PATH.parent / "HcsTypedConfiguration.schema.json").open(encoding="utf-8-sig") as typed_file:
            cls.typed_schema = json.load(typed_file)
        Draft7Validator.check_schema(cls.schema)
        resolver = RefResolver.from_schema(
            cls.schema,
            store={"HcsTypedConfiguration.schema.json": cls.typed_schema},
        )
        cls.validator = Draft7Validator(cls.schema, resolver=resolver)

    def assert_valid(self, instance):
        self.assertEqual([], list(self.validator.iter_errors(instance)))

    def assert_invalid(self, instance):
        self.assertTrue(list(self.validator.iter_errors(instance)))

    def test_base_versions_one_through_nine_are_supported(self):
        for version in range(1, 10):
            with self.subTest(version=version):
                self.assert_valid(vm_config(version))

    def test_future_version_is_rejected(self):
        self.assert_invalid(vm_config(10))

    def test_typed_linux_kernel_direct_requires_v9_linux_and_no_secure_boot(self):
        direct = {"KernelFilePath": r"C:\vm\vmlinux", "InitRdPath": r"C:\vm\initrd", "KernelCmdLine": "console=ttyS0"}
        self.assert_valid(vm_config(9, LinuxKernelDirect=direct, SecureBoot=False))
        self.assert_invalid(vm_config(8, LinuxKernelDirect=direct, SecureBoot=False))
        self.assert_invalid(vm_config(9, LinuxKernelDirect=direct, SecureBoot=True))
        self.assert_invalid(vm_config(9, LinuxKernelDirect=direct, SecureBoot=False, GuestType="Windows"))
        self.assert_invalid(vm_config(9, LinuxKernelDirect=direct, SecureBoot=False, ComPorts={"UefiConsole": "ComPort1"}))
        self.assert_invalid(vm_config(9, LinuxKernelDirect={}, SecureBoot=False))
        self.assert_invalid(vm_config(9, LinuxKernelDirect={"KernelFilePath": "vmlinux"}, SecureBoot=False))

    def test_typed_uefi_boot_selects_v9_guid_and_lun_zero_only(self):
        controller = "f9aece7c-4c3c-4049-9fb1-1e43be9e7c75"
        boot = {"ControllerId": controller, "Location": 0, "StopOnBootFailure": False}
        scsi = {"ScsiControllers": [{"Id": controller}], "ScsiDevices": [
            {"Type": "VirtualDisk", "Path": "boot.vhdx", "ControllerId": controller, "Location": 0}
        ]}
        self.assert_valid(vm_config(9, UefiScsiBoot=boot, **scsi))
        self.assert_invalid(vm_config(8, UefiScsiBoot=boot, **scsi))
        self.assert_invalid(vm_config(9, UefiScsiBoot={**boot, "Location": 1}, **scsi))
        self.assert_invalid(vm_config(9, UefiScsiBoot={**boot, "ControllerId": "friendly name"}, **scsi))
        self.assert_invalid(vm_config(9, UefiScsiBoot={**boot, "StopOnBootFailure": 0}, **scsi))
        self.assert_invalid(vm_config(9, UefiScsiBoot=boot))
        self.assert_invalid(vm_config(9, UefiScsiBoot=boot, LinuxKernelDirect={"KernelFilePath": "C:/vmlinux"}, SecureBoot=False, **scsi))

    def test_hcs_guest_timezone_and_battery_require_version_five(self):
        # Explicit false is still a configured timezone choice, while battery
        # is only persisted when enabled. Both are version-5 config features.
        self.assert_invalid(vm_config(4, HcsUseHostTimeZone=False))
        self.assert_invalid(vm_config(4, HcsUseHostTimeZone=True))
        self.assert_valid(vm_config(5, HcsUseHostTimeZone=False))
        self.assert_valid(vm_config(5, HcsUseHostTimeZone=True))
        self.assert_invalid(vm_config(4, HcsBattery=True))
        self.assert_valid(vm_config(5, HcsBattery=True))

    def test_version_eight_accepts_global_and_scoped_identity(self):
        self.assert_valid(vm_config(8, HcsIdentity=None))
        self.assert_valid(vm_config(8, HcsIdentity={
            "NamespaceId": "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee",
            "KernelId": "12345678-1234-1234-1234-123456789abc",
        }))

    def test_v8_virtual_devices_require_v8_and_coexist(self):
        ports = [{
            "PortId": 2,
            "Name": "control",
            "NamedPipe": r"\\.\pipe\NanaBox.Control",
            "Description": "control channel",
        }]
        pmem = {
            "Backing": "Virtual",
            "MaximumCount": 4,
            "Devices": {"0": {
                "HostPath": r"C:\fixture\pmem.vhdx",
                "ReadOnly": True,
                "ImageFormat": "Vhdx",
            }},
        }
        self.assert_invalid(vm_config(7, VirtioSerialPorts=ports))
        self.assert_invalid(vm_config(7, VirtualPMem=pmem))
        self.assert_valid(vm_config(8, VirtioSerialPorts=ports, VirtualPMem=pmem))

    def test_virtual_pci_v8_compatibility_boundary(self):
        virtual_pci = {
            "PciInstanceA": {
                "Functions": [{
                    "DeviceInstancePath": r"PCI\VEN_1234&DEV_5678\1&ABCDEF&0&00",
                    "VirtualFunction": 0,
                }],
                "PropagateNumaAffinity": False,
            },
        }
        self.assert_invalid(vm_config(7, VirtualPci=virtual_pci))
        self.assert_invalid(vm_config(10, VirtualPci=virtual_pci))

        self.assert_valid(vm_config(8, HcsIdentity=None, VirtualPci=virtual_pci))
        self.assert_valid(vm_config(8, HcsIdentity={
            "NamespaceId": "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee",
            "KernelId": "12345678-1234-1234-1234-123456789abc",
        }, VirtualPci=virtual_pci))

        missing_identity = vm_config(8, VirtualPci=virtual_pci)["NanaBox"]
        missing_identity.pop("HcsIdentity")
        self.assert_invalid({"NanaBox": missing_identity})

    def test_legacy_version_without_checkpoint_policy_remains_valid(self):
        self.assert_valid(vm_config(4))

    def test_checkpoint_policy_requires_version_five(self):
        policy = {"Enabled": True, "Mode": "Production"}
        self.assert_invalid(vm_config(4, CheckpointSettings=policy))
        self.assert_valid(vm_config(5, CheckpointSettings=policy))

    def test_physical_disk_identity_rejects_null_boolean_and_unsigned_overflow(self):
        for identity in (None, True, 18446744073709551616):
            with self.subTest(identity=identity):
                self.assert_invalid(vm_config(5, ScsiDevices=[{
                    "Type": "PhysicalDevice",
                    "Path": r"\\.\PhysicalDrive7",
                    "PhysicalDiskIdentity": identity,
                }]))

    def test_dynamic_mac_with_last_observed_address_is_valid(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "MacAddress": "00-15-5D-12-34-56",
        }]))

    def test_explicit_mac_mode_requires_version_four(self):
        self.assert_invalid(vm_config(3, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
        }]))

    def test_dynamic_stale_mac_metadata_does_not_apply_static_unicast_rules(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "MacAddress": "01-00-5E-00-00-01",
        }]))

    def test_static_mac_compact_and_colon_forms_are_valid(self):
        for address in ("00155d123456", "00:15:5d:12:34:56"):
            with self.subTest(address=address):
                self.assert_valid(vm_config(4, NetworkAdapters=[{
                    "Connected": True,
                    "MacAddressMode": "Static",
                    "MacAddress": address,
                }]))

    def test_static_mac_requires_nonzero_unicast_address(self):
        for adapter in (
            {"Connected": True, "MacAddressMode": "Static"},
            {"Connected": True, "MacAddressMode": "Static", "MacAddress": "00-00-00-00-00-00"},
            {"Connected": True, "MacAddressMode": "Static", "MacAddress": "01-00-5E-00-00-01"},
        ):
            with self.subTest(adapter=adapter):
                self.assert_invalid(vm_config(4, NetworkAdapters=[adapter]))

    def test_unknown_port_setting_is_rejected(self):
        self.assert_invalid(vm_config(3, NetworkAdapters=[{
            "Connected": True,
            "PortSettings": {"UnknownPolicy": True},
        }]))

    def test_port_settings_require_version_three(self):
        adapter = {"Connected": True, "PortSettings": {}}
        self.assert_invalid(vm_config(2, NetworkAdapters=[adapter]))
        self.assert_valid(vm_config(3, NetworkAdapters=[adapter]))

    def test_mac_and_port_features_use_the_highest_required_version(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "PortSettings": {},
        }]))

    def test_adapter_scsi_and_video_properties_require_objects_of_expected_types(self):
        cases = (
            {"NetworkAdapters": {}},
            {"ScsiDevices": {}},
            {"VideoMonitor": []},
        )
        for properties in cases:
            with self.subTest(properties=properties):
                self.assert_invalid(vm_config(1, **properties))

    def test_legacy_physical_disk_without_identity_remains_readable(self):
        self.assert_valid(vm_config(1, ScsiDevices=[{
            "Type": "PhysicalDevice",
            "Path": r"\\.\PhysicalDrive7",
        }]))

    def test_physical_disk_identity_must_be_a_string_when_present(self):
        self.assert_invalid(vm_config(1, ScsiDevices=[{
            "Type": "PhysicalDevice",
            "Path": r"\\.\PhysicalDrive7",
            "PhysicalDiskIdentity": 7,
        }]))

    def test_plan9_share_requires_path(self):
        self.assert_invalid(vm_config(4, Plan9Shares=[{"Name": "Share"}]))

    def test_gpu_list_requires_selected_devices(self):
        self.assert_invalid(vm_config(1, Gpu={"AssignmentMode": "List"}))

    def test_guest_filesystem_access_defaults_and_disabled_preferences_are_valid(self):
        self.assert_valid(vm_config(4, GuestFilesystemAccess={}))
        self.assert_valid(vm_config(4, GuestFilesystemAccess={"Enabled": False}))
        self.assert_valid(vm_config(4, GuestFilesystemAccess={"Enabled": False, "ReadOnly": False}))

    def test_guest_filesystem_access_enabled_requires_alias_and_explicit_sid(self):
        valid = {
            "Enabled": True,
            "ReadOnly": True,
            "Alias": "GuestFiles",
            "AuthorizedUserSids": ["S-1-5-21-111-222-333-1001"],
        }
        self.assert_valid(vm_config(4, GuestFilesystemAccess=valid))
        for access in (
            {"Enabled": True, "AuthorizedUserSids": valid["AuthorizedUserSids"]},
            {"Enabled": True, "Alias": "GuestFiles"},
            {"Enabled": True, "Alias": "", "AuthorizedUserSids": valid["AuthorizedUserSids"]},
            {"Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": []},
        ):
            with self.subTest(access=access):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess=access))

    def test_guest_filesystem_access_rejects_unknown_keys_and_wrong_types(self):
        for access in (
            None,
            [],
            {"Enabled": "false"},
            {"ReadOnly": 1},
            {"Alias": 7},
            {"AuthorizedUserSids": "S-1-5-21-1-2-3-4"},
            {"AuthorizedUserSids": [7]},
            {"Unknown": True},
        ):
            with self.subTest(access=access):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess=access))

    def test_guest_filesystem_access_accepts_canonical_windows_and_entra_sids(self):
        for sid in (
            "S-1-5-21-111-222-333-1001",
            "S-1-12-1-321-654-987-123",
            "S-1-5-21-4294967295-0-0-4294967295",
        ):
            with self.subTest(sid=sid):
                self.assert_valid(vm_config(4, GuestFilesystemAccess={
                    "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": [sid],
                }))

    def test_guest_filesystem_access_rejects_noncanonical_sid_shapes(self):
        for sid in (
            "S-1-5-21-01-2-3-4",
            "S-1-5-21-1-2-3",
            "S-1-5-21-1-2-3-4-5",
            "S-1-5-22-1-2-3-4",
            "S-1-5-32-544",
        ):
            with self.subTest(sid=sid):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess={
                    "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": [sid],
                }))

    def test_guest_filesystem_access_enforces_collection_and_alias_lengths(self):
        sids = [f"S-1-5-21-111-222-333-{index}" for index in range(64)]
        self.assert_valid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "a" * 200, "AuthorizedUserSids": sids,
        }))
        self.assert_invalid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "a" * 201, "AuthorizedUserSids": sids[:1],
        }))
        self.assert_invalid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": sids + ["S-1-5-21-111-222-333-999"],
        }))


if __name__ == "__main__":
    unittest.main()
