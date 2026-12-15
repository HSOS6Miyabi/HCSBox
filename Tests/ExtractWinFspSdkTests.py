#!/usr/bin/env python3
"""Portable fixture and optional genuine pinned MSI verification."""
import hashlib
import os
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

import ExtractWinFspSdk as sdk


class WinFspSdkExtraction(unittest.TestCase):
    def test_mszip_folder_uses_the_prior_block_dictionary(self):
        first = b"winfsp-fixture_" * 1000
        second = first[130:5000] + b"test-second"
        blocks = []
        for raw, dictionary in ((first, None), (second, first)):
            options = {"zdict": dictionary} if dictionary else {}
            compressor = zlib.compressobj(wbits=-15, **options)
            packed = b"CK" + compressor.compress(raw) + compressor.flush()
            blocks.append(struct.pack("<IHH", 0, len(packed), len(raw)) + packed)
        self.assertEqual(sdk.unpack_folder(b"".join(blocks), 0, 2), first + second)
        with self.assertRaises(ValueError):
            sdk.unpack_folder(b"".join(blocks)[:-1], 0, 2)
        damaged = bytearray(blocks[0])
        damaged[8:10] = b"NC"
        with self.assertRaises(ValueError):
            sdk.unpack_folder(damaged, 0, 1)

    def test_wrong_hash_creates_no_sdk(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            bad = path / "wrong.msi"
            bad.write_bytes(b"0" * sdk.MSI_SIZE)
            with self.assertRaisesRegex(ValueError, "repository pin"):
                sdk.extract(bad, path / "sdk")
            self.assertFalse((path / "sdk").exists())

    def test_existing_destination_not_reused(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "sdk"
            output.mkdir()
            sentinel = output / "previous"
            sentinel.write_text("keep")
            with self.assertRaises((OSError, ValueError)):
                sdk.create_private_destination(output)
            self.assertEqual(sentinel.read_text(), "keep")

    @unittest.skipIf(os.name == "nt", "Windows symlink creation may require extra privilege")
    def test_redirected_parent_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            real = root / "real"
            real.mkdir()
            alias = root / "alias"
            alias.symlink_to(real, target_is_directory=True)
            with self.assertRaises(ValueError):
                sdk.create_private_destination(alias / "sdk")
            self.assertFalse((real / "sdk").exists())

    @unittest.skipUnless(os.environ.get("HCSBOX_PINNED_WINFSP_MSI"), "provide pinned MSI for genuine package check")
    def test_genuine_asset_writes_only_approved_build_inputs(self):
        installer = Path(os.environ["HCSBOX_PINNED_WINFSP_MSI"])
        with tempfile.TemporaryDirectory() as directory:
            output = sdk.extract(installer, Path(directory) / "sdk")
            files = {p.relative_to(output).as_posix(): p for p in output.rglob("*") if p.is_file()}
            self.assertEqual(set(files), {path for path, _ in sdk.MEMBERS.values()})
            for path, size in sdk.MEMBERS.values():
                self.assertEqual(files[path].stat().st_size, size)
            hashes = {
                "inc/winfsp/winfsp.h": "b8e5c3320bfb58d086ee622dd13370eb38a49e1142877c9d8af827515f916540",
                "lib/winfsp-a64.lib": "dc0762795746d866a7e5435deb55fbf3daee4caa30c2059eb24af0dbc55b0b92",
                "lib/winfsp-x64.lib": "41ee9db17da0196aed067605caa719443142f74c0fa8e7800d2acb3fabf78354",
            }
            for name, digest in hashes.items():
                self.assertEqual(hashlib.sha256(files[name].read_bytes()).hexdigest(), digest)


if __name__ == "__main__":
    unittest.main()
