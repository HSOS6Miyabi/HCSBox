#!/usr/bin/env python3
"""Opt-in offline signer for the gated HCSBox native x64 Guest Tool update lane."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import tempfile

MARKER = b"NBUPX64\x01"
P256_SPKI_PREFIX = bytes.fromhex("3059301306072a8648ce3d020106082a8648ce3d03010703420004")
P256_ORDER = int("FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551", 16)
MAX_CORE = 32 * 1024 * 1024
MAX_UNINSTALLER = 512 * 1024


def sha(data):
    return hashlib.sha256(data).digest()


def member(path, limit):
    # Read once, then sign and write exactly this in-memory byte snapshot.
    initial = path.lstat()
    if not stat.S_ISREG(initial.st_mode) or initial.st_nlink != 1 or (
        getattr(initial, "st_file_attributes", 0) & 0x400
    ):
        raise ValueError("Update members must be regular, unlinked files.")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NOFOLLOW", 0)
    with os.fdopen(os.open(path, flags), "rb") as handle:
        opened = os.fstat(handle.fileno())
        if opened.st_nlink != 1 or not os.path.samestat(initial, opened):
            raise ValueError("An update member changed while opening.")
        data = handle.read(limit + 1)
        after = os.fstat(handle.fileno())
        if not data or len(data) > limit or (
            len(data), opened.st_mtime_ns, opened.st_ctime_ns
        ) != (after.st_size, after.st_mtime_ns, after.st_ctime_ns) or len(data) != opened.st_size:
            raise ValueError("An update member is empty, oversized or changed while reading.")
        return data


def require_x64(core):
    if len(core) < 64 or core[:2] != b"MZ":
        raise ValueError("The core is not a native x64 PE executable.")
    offset, = struct.unpack_from("<I", core, 60)
    if offset < 64 or offset + 26 > len(core) or core[offset:offset + 4] != b"PE\0\0":
        raise ValueError("The core is not a native x64 PE executable.")
    machine, = struct.unpack_from("<H", core, offset + 4)
    optional_size, flags, magic = struct.unpack_from("<HHH", core, offset + 20)
    if (machine != 0x8664 or magic != 0x20B or not flags & 2 or flags & 0x2000
            or optional_size < 112 or offset + 24 + optional_size > len(core)):
        raise ValueError("The core is not a native x64 PE executable.")


def p1363(der):
    # P-256 signatures are short-form canonical DER: SEQUENCE of two positive
    # INTEGERs. CNG consumes the corresponding fixed-width r||s.
    if len(der) > 72 or len(der) < 8 or der[0] != 0x30 or der[1] != len(der) - 2:
        raise ValueError("Invalid ECDSA signature encoding.")
    index = 2
    result = bytearray()
    for _ in range(2):
        if index + 2 > len(der) or der[index] != 2:
            raise ValueError("Invalid ECDSA integer encoding.")
        size = der[index + 1]
        start = index + 2
        index = start + size
        integer = der[start:index]
        if (not 1 <= size <= 33 or index > len(der) or integer[0] & 0x80
                or (size > 1 and integer[0] == 0 and not integer[1] & 0x80)):
            raise ValueError("Invalid ECDSA integer encoding.")
        value = int.from_bytes(integer, "big")
        if not 0 < value < P256_ORDER:
            raise ValueError("ECDSA integer outside P-256 range.")
        result += value.to_bytes(32, "big")
    if index != len(der):
        raise ValueError("Trailing ECDSA signature bytes.")
    return bytes(result)


def openssl(binary, arguments, data=None):
    # Never print commands, key references, provider output or passphrases.
    try:
        return subprocess.run(
            [binary, *arguments], input=data if data is not None else b"",
            capture_output=True, check=True, timeout=60,
        ).stdout
    except (OSError, subprocess.SubprocessError) as error:
        raise ValueError("OpenSSL operation failed; require a supported deterministic P-256 signing provider.") from error


def build(args):
    if not re.fullmatch("[0-9a-fA-F]{64}", args.publisher_spki_sha256):
        raise ValueError("Provide the separately trusted P-256 publisher SPKI SHA-256.")
    # A key reference is opt-in. No searching the workspace or using an
    # arbitrary discovered identity. URI credentials are not accepted.
    key = args.key_ref
    if not key or key.startswith("-") or any(ord(c) < 32 for c in key) or re.search(
        "pin-value|passphrase|password", key, re.IGNORECASE
    ):
        raise ValueError("Provide an explicit key path or provider URI without credentials.")
    if not key.startswith("pkcs11:"):
        key = str(Path(key).resolve(strict=True))
    password = "file:" + str(args.passphrase_file.resolve(strict=True)) if args.passphrase_file else "pass:"
    core = member(args.core, MAX_CORE)
    uninstall = member(args.uninstaller, MAX_UNINSTALLER)
    require_x64(core)
    manifest = MARKER + struct.pack(">I", len(core)) + sha(core) + struct.pack(">I", len(uninstall)) + sha(uninstall)
    digest = sha(manifest)
    public = openssl(args.openssl, ["pkey", "-in", key, "-passin", password, "-pubout", "-outform", "DER"])
    if (len(public) != len(P256_SPKI_PREFIX) + 64 or not public.startswith(P256_SPKI_PREFIX)
            or sha(public).hex() != args.publisher_spki_sha256.lower()):
        raise ValueError("The selected key does not match the trusted P-256 publisher SPKI.")
    operation = ["pkeyutl", "-sign", "-inkey", key, "-passin", password,
                 "-pkeyopt", "digest:sha256", "-pkeyopt", "nonce-type:1"]
    signature = openssl(args.openssl, operation, digest)
    if signature != openssl(args.openssl, operation, digest):
        raise ValueError("The signing provider did not produce a deterministic signature.")
    raw = p1363(signature)
    output = args.output.absolute()
    if output.exists() or output.is_symlink():
        raise ValueError("Refusing to overwrite an existing output.")
    # Verify with the independently matched public key before publishing.
    with tempfile.TemporaryDirectory(prefix="hcsbox-native-sign-") as work:
        root = Path(work)
        (root / "publisher.der").write_bytes(public)
        (root / "signature.der").write_bytes(signature)
        openssl(args.openssl, ["pkeyutl", "-verify", "-pubin", "-keyform", "DER",
            "-inkey", str(root / "publisher.der"), "-sigfile", str(root / "signature.der"),
            "-pkeyopt", "digest:sha256"], digest)
    with tempfile.NamedTemporaryFile(prefix=".hcsbox-native-", dir=output.parent, delete=False) as pending:
        path = Path(pending.name)
        try:
            with pending:
                for data in (manifest, raw, core, uninstall):
                    pending.write(data)
                pending.flush()
                os.fsync(pending.fileno())
            # Atomic no-clobber publication. No unsigned or partial output.
            os.link(path, output)
        finally:
            path.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core", type=Path, required=True)
    parser.add_argument("--uninstaller", type=Path, required=True)
    parser.add_argument("--key-ref", required=True, help="Explicit publisher key path or configured PKCS#11 URI")
    parser.add_argument("--publisher-spki-sha256", required=True, help="Expected externally trusted P-256 SPKI digest")
    parser.add_argument("--passphrase-file", type=Path, help="Optional protected key passphrase file")
    parser.add_argument("--openssl", default="openssl", help="OpenSSL 3.2+ with deterministic ECDSA support")
    parser.add_argument("--output", type=Path, required=True)
    try:
        build(parser.parse_args())
    except OSError:
        parser.exit(1, "Cannot create signed native Guest Tool package: file operation failed.\n")
    except ValueError as error:
        parser.exit(1, f"Cannot create signed native Guest Tool package: {error}\n")


if __name__ == "__main__":
    main()
