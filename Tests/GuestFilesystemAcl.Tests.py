"""Validate synthetic guest ACLs with native Windows APIs; no mounts or guests.

Run on Windows: python Tests/GuestFilesystemAcl.Tests.py
"""
import ctypes
import unittest

import GuestFilesystemIntegration as integration


CALLER = "S-1-5-21-111-222-333-1001"
OTHER = "S-1-5-21-111-222-333-1002"


class CallerAclTests(unittest.TestCase):
    def check_acl(self, sddl, writable=False, sid=CALLER):
        return integration.assert_caller_acl_text(sddl, "synthetic", writable, sid)

    def test_literal_sid_and_equivalent_numeric_rights(self):
        for writable, rights in ((False, "0x1200a9"), (True, "FA"),
                                 (True, "0x1f01ff")):
            with self.subTest(writable=writable, rights=rights):
                sddl = f"D:P(A;;{rights};;;{CALLER})(A;;0x1f01ff;;;S-1-5-18)"
                self.assertEqual(self.check_acl(sddl, writable), sddl)

    def test_local_administrator_alias_requires_exact_resolved_sid(self):
        descriptor = ctypes.c_void_p()
        text = ctypes.c_wchar_p()
        try:
            if not integration.advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    "D:(A;;FA;;;LA)", 1, ctypes.byref(descriptor), None):
                raise ctypes.WinError(ctypes.get_last_error())
            present, defaulted = ctypes.c_int(), ctypes.c_int()
            dacl, ace = ctypes.c_void_p(), ctypes.c_void_p()
            if not integration.advapi.GetSecurityDescriptorDacl(
                    descriptor, ctypes.byref(present), ctypes.byref(dacl), ctypes.byref(defaulted)):
                raise ctypes.WinError(ctypes.get_last_error())
            if not integration.advapi.GetAce(dacl, 0, ctypes.byref(ace)):
                raise ctypes.WinError(ctypes.get_last_error())
            if not integration.advapi.ConvertSidToStringSidW(
                    ctypes.c_void_p(ace.value + 8), ctypes.byref(text)):
                raise ctypes.WinError(ctypes.get_last_error())
            for writable, rights in ((False, "0x1200a9"), (True, "FA")):
                sddl = f"D:P(A;;FA;;;SY)(A;;{rights};;;LA)"
                with self.subTest(writable=writable):
                    self.assertEqual(self.check_acl(sddl, writable, text.value), sddl)
                    with self.assertRaises(AssertionError):
                        self.check_acl(sddl, writable, OTHER)
        finally:
            if text.value:
                integration.kernel32.LocalFree(text)
            if descriptor.value:
                integration.kernel32.LocalFree(descriptor)

    def test_rejects_broad_wrong_missing_and_duplicate_trustees(self):
        for trustee in ("WD", "BA", "BU", OTHER):
            with self.subTest(trustee=trustee):
                with self.assertRaises(AssertionError):
                    self.check_acl(f"D:P(A;;FA;;;SY)(A;;0x1200a9;;;{trustee})")
        for aces in ("", "(A;;FA;;;SY)",
                     f"(A;;0x1200a9;;;{CALLER})(A;;0x1200a9;;;{CALLER})",
                     f"(A;;FA;;;SY)(A;;0x1200a9;;;{CALLER})(A;;FR;;;WD)"):
            with self.subTest(aces=aces):
                with self.assertRaises(AssertionError):
                    self.check_acl("D:P" + aces)

    def test_rejects_wrong_masks_denies_and_flags(self):
        for writable, caller_ace, system_ace in (
                (False, f"(A;;FA;;;{CALLER})", "(A;;FA;;;SY)"),
                (True, f"(A;;0x1200a9;;;{CALLER})", "(A;;FA;;;SY)"),
                (False, f"(A;;0x1200a9;;;{CALLER})", "(A;;FR;;;SY)"),
                (False, f"(D;;0x1200a9;;;{CALLER})", "(A;;FA;;;SY)"),
                (False, f"(A;OI;0x1200a9;;;{CALLER})", "(A;;FA;;;SY)")):
            with self.subTest(writable=writable, caller_ace=caller_ace, system_ace=system_ace):
                with self.assertRaises(AssertionError):
                    self.check_acl("D:P" + system_ace + caller_ace, writable)


if __name__ == "__main__":
    unittest.main()
