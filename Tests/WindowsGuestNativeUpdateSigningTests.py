#!/usr/bin/env python3
"""Uses throwaway signing keys only and never invokes a guest or publisher."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

SIGNER = Path(__file__).resolve().parents[1] / "GuestTool/BuildWindowsGuestNativeUpdate.py"
OPENSSL = os.environ.get("HCSBOX_TEST_OPENSSL", "openssl")


def ssl(*args, data=None):
    return subprocess.run([OPENSSL, *map(str, args)], input=data, capture_output=True, check=True).stdout


class NativeUpdateSigning(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.key = self.root / "fixture.key"
        ssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-out", self.key)
        self.public = ssl("pkey", "-in", self.key, "-pubout", "-outform", "DER")
        self.pin = hashlib.sha256(self.public).hexdigest()
        self.core = self.root / "nanabox-guest-tool.exe"
        self.uninstaller = self.root / "UninstallWindowsGuest.ps1"
        image = bytearray(256)
        image[:2] = b"MZ"
        struct.pack_into("<I", image, 60, 64)
        image[64:68] = b"PE\0\0"
        struct.pack_into("<H", image, 68, 0x8664)
        struct.pack_into("<HHH", image, 84, 112, 2, 0x20B)
        self.core.write_bytes(image)
        self.uninstaller.write_bytes(b"# fixture\n")
        self.output = self.root / "update.bin"

    def invoke(self, output=None, **overrides):
        values = dict(core=self.core, uninstaller=self.uninstaller,
            key_ref=self.key, publisher_spki_sha256=self.pin, output=output or self.output, openssl=OPENSSL)
        values.update(overrides)
        args = [sys.executable, "-B", str(SIGNER)]
        for name, value in values.items():
            if value is not None:
                args.extend(("--" + name.replace("_", "-"), str(value)))
        return subprocess.run(args, capture_output=True)

    def test_deterministic_package_matches_worker_and_signature(self):
        # The stock Ubuntu 24.04 runner's OpenSSL 3.0 lacks the provider
        # parameter introduced in 3.2. Only that known failure can skip
        # the positive case, and first verify the product refuses it.
        probe = subprocess.run(
            [OPENSSL, "pkeyutl", "-sign", "-inkey", str(self.key),
             "-pkeyopt", "digest:sha256", "-pkeyopt", "nonce-type:1"],
            input=hashlib.sha256(b"deterministic capability fixture").digest(),
            capture_output=True, timeout=10)
        diagnostic = probe.stderr.lower()
        unsupported = b"nonce-type:1" in diagnostic and (
            b"command not supported" in diagnostic or b"can't set parameter" in diagnostic)
        if probe.returncode and unsupported:
            rejected = self.invoke()
            self.assertNotEqual(rejected.returncode, 0, "unsupported provider must fail closed")
            self.assertFalse(self.output.exists(), "unsupported provider left an output")
            self.skipTest("OpenSSL lacks deterministic ECDSA (unsigned-output refusal verified)")
        self.assertEqual(probe.returncode, 0, probe.stderr.decode(errors="replace"))
        second = self.root / "second.bin"
        for path in (self.output, second):
            result = self.invoke(path)
            self.assertEqual(result.returncode, 0, result.stderr.decode())
        data = self.output.read_bytes()
        self.assertEqual(data, second.read_bytes())
        core, uninstall = self.core.read_bytes(), self.uninstaller.read_bytes()
        expect = b"NBUPX64\x01" + struct.pack(">I", len(core)) + hashlib.sha256(core).digest() + (
            struct.pack(">I", len(uninstall)) + hashlib.sha256(uninstall).digest())
        self.assertEqual(data[:80], expect)
        self.assertEqual(data[144:], core + uninstall)

        def integer(value):
            value = value.lstrip(b"\0")
            if value[0] & 0x80:
                value = b"\0" + value
            return bytes([2, len(value)]) + value

        sig = integer(data[80:112]) + integer(data[112:144])
        signature = self.root / "signature.der"
        signature.write_bytes(bytes([0x30, len(sig)]) + sig)
        public = self.root / "public.der"
        public.write_bytes(self.public)
        ssl("pkeyutl", "-verify", "-pubin", "-inkey", public, "-keyform", "DER",
            "-sigfile", signature, "-pkeyopt", "digest:sha256", data=hashlib.sha256(expect).digest())

    def test_missing_key_reference_or_wrong_publisher_produces_nothing(self):
        self.assertNotEqual(self.invoke(key_ref=None).returncode, 0)
        self.assertNotEqual(self.invoke(publisher_spki_sha256="0" * 64).returncode, 0)
        self.assertFalse(self.output.exists())

    def test_other_ec_curve_rejected_even_with_matching_fingerprint(self):
        ssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:secp384r1", "-out", self.key)
        public = ssl("pkey", "-in", self.key, "-pubout", "-outform", "DER")
        self.assertNotEqual(self.invoke(publisher_spki_sha256=hashlib.sha256(public).hexdigest()).returncode, 0)
        self.assertFalse(self.output.exists())

    def test_wrong_architecture_and_oversized_member_rejected(self):
        native_core = self.core.read_bytes()
        image = bytearray(native_core)
        struct.pack_into("<H", image, 68, 0xAA64)
        self.core.write_bytes(image)
        self.assertNotEqual(self.invoke().returncode, 0)
        self.core.write_bytes(native_core)
        self.uninstaller.write_bytes(b"x" * (512 * 1024 + 1))
        self.assertNotEqual(self.invoke().returncode, 0)
        self.assertFalse(self.output.exists())

    def test_linked_member_and_existing_output_refused(self):
        link = self.root / "alias.exe"
        os.link(self.core, link)
        self.assertNotEqual(self.invoke().returncode, 0)
        self.assertFalse(self.output.exists())
        link.unlink()
        self.output.write_bytes(b"do not overwrite")
        self.assertNotEqual(self.invoke().returncode, 0)
        self.assertEqual(self.output.read_bytes(), b"do not overwrite")

    def test_missing_provider_cannot_leave_unsigned_output(self):
        self.assertNotEqual(self.invoke(openssl=self.root / "missing-openssl").returncode, 0)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
