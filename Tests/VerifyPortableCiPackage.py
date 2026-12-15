"""Verify assembly metadata and PE machines without loading or extracting the ZIP."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import re
import struct
import zipfile

MARKER = "CI-NOT-LIVE-ACCEPTED.txt"
MACHINES = {"GuestTools/nanabox-plan9-winfsp.exe": 0x8664,
            "GuestTools/arm64/nanabox-plan9-winfsp.exe": 0xaa64}
LINUX_HELPERS = {"GuestTools/nanabox-guest-files": 62,
                 "GuestTools/linux-arm64/nanabox-guest-files": 183}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def pe_identity(archive, member):
    with archive.open(member) as handle:
        prefix = handle.read(64)
        require(len(prefix) == 64 and prefix[:2] == b"MZ", "invalid DOS header")
        offset, = struct.unpack_from("<I", prefix, 60)
        require(64 <= offset <= 1 << 20, "invalid PE header offset")
        remainder = handle.read(offset - 64 + 6)
        tail = remainder[offset - 64:]
        require(len(tail) == 6 and tail[:4] == b"PE\0\0", "invalid PE header")
        digest = hashlib.sha256()
        digest.update(prefix)
        digest.update(remainder)
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
        return struct.unpack_from("<H", tail, 4)[0], digest.hexdigest()


def verify(path, commit, client_root):
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "invalid source commit")
    with zipfile.ZipFile(path) as archive:
        entries = {}
        for info in archive.infolist():
            path = info.filename.rstrip("/")
            parts = path.split("/")
            require(all(parts) and all(x not in (".", "..") for x in parts)
                    and "\\" not in path and ":" not in path and path == str(PurePosixPath(path)),
                    "invalid archive path")
            key = path.casefold()
            require(key not in entries, "duplicate archive path")
            entries[key] = info
        marker = entries[MARKER.casefold()]
        require(0 < marker.file_size <= 2048, "invalid CI marker size")
        lines = archive.read(marker).decode("utf-8-sig").splitlines()
        require(f"CI package for source {commit}" in lines and "Not a release artifact." in lines,
                "missing or incorrect CI-only marker")
        for member, wanted in MACHINES.items():
            info = entries[member.casefold()]
            require(info.file_size <= 256 * 1024 * 1024, "oversize WinFsp client")
            machine, digest = pe_identity(archive, info)
            require(machine == wanted, f"incorrect WinFsp executable architecture: {member}")
            if client_root is not None:
                arch = "x64" if wanted == 0x8664 else "arm64"
                with (client_root / arch / "nanabox-plan9-winfsp.exe").open("rb") as compiled:
                    expected = hashlib.file_digest(compiled, "sha256").hexdigest()
                require(digest == expected, f"WinFsp bytes differ from the compiled client: {member}")
        for member, wanted in LINUX_HELPERS.items():
            with archive.open(entries[member.casefold()]) as handle:
                prefix = handle.read(20)
            require(len(prefix) == 20 and prefix[:6] == b"\x7fELF\x02\x01"
                    and struct.unpack_from("<H", prefix, 18)[0] == wanted,
                    f"incorrect Linux guest filesystem helper architecture: {member}")
        for architecture in ("x64", "arm64"):
            for member in ("NanaBox.exe", "NanaBox.DesktopHost.exe", "resources.pri",
                           "NanaBox.OciLayerImport.exe"):
                item = entries[f"{architecture}/{member}".casefold()]
                require(item.file_size > 0 and not item.is_dir(), "empty host package entry")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive")
    parser.add_argument("source_commit")
    parser.add_argument("--client-root", type=Path)
    args = parser.parse_args()
    try:
        verify(args.archive, args.source_commit, args.client_root)
    except (OSError, zipfile.BadZipFile, ValueError, KeyError) as error:
        parser.exit(1, f"CI-only package verification failed: {error}\n")
    print("CI-only archive matches the source marker and WinFsp architectures. No native acceptance.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
