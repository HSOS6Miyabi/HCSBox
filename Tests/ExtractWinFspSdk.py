#!/usr/bin/env python3
"""Extract only pinned WinFsp build inputs. Does not execute the MSI."""
import argparse
import hashlib
import os
from pathlib import Path
import stat
import struct
import zlib

MSI_URL = "https://github.com/winfsp/winfsp/releases/download/v2.2/winfsp-2.2.26323.msi"
MSI_SIZE = 2220032
MSI_DIGEST = "36ce01f9eedbbe6842b7fb4bedc79d7d4f71983e8aceb6877b46a07b331c7e19"
CAB_DIGEST = "c0dd4e513f8d3696f651b971c34fc2d06bbbc7f9010bfc29a35978fef9607761"
# Byte extents of WinFsp.cab, audited against the official pinned MSI's
# compound-file FAT. Only used after verifying the exact entire MSI.
CAB_EXTENTS = ((20480, 4096), (16384, 4096), (24576, 1166892))
# CAB member -> exact MSI destination under the SDK, from File/Component/Directory.
MEMBERS = {
    "License.txt": ("License.txt", 36658),
    "fsctl.h": ("inc/winfsp/fsctl.h", 31685),
    "winfsp.h": ("inc/winfsp/winfsp.h", 94418),
    "launch.h": ("inc/winfsp/launch.h", 13026),
    "fuse.h": ("inc/fuse/fuse.h", 9887),
    "fuse_common.h": ("inc/fuse/fuse_common.h", 6272),
    "fuse_opt.h": ("inc/fuse/fuse_opt.h", 3852),
    "winfsp_fuse.h": ("inc/fuse/winfsp_fuse.h", 10962),
    "winfsp_x64.lib": ("lib/winfsp-x64.lib", 55054),
    "winfsp_a64.lib": ("lib/winfsp-a64.lib", 55054),
}


def linked(details):
    return stat.S_ISLNK(details.st_mode) or bool(getattr(details, "st_file_attributes", 0) & 0x400)


def verified_cab(msi):
    if len(msi) != MSI_SIZE or hashlib.sha256(msi).hexdigest() != MSI_DIGEST:
        raise ValueError("WinFsp MSI size or SHA-256 differs from the repository pin.")
    cab = b"".join(msi[offset:offset + count] for offset, count in CAB_EXTENTS)
    if hashlib.sha256(cab).hexdigest() != CAB_DIGEST:
        raise ValueError("WinFsp embedded cabinet does not match the audited byte extents.")
    return cab


def unpack_folder(cab, offset, count):
    output = bytearray()
    for _ in range(count):
        if offset + 8 > len(cab):
            raise ValueError("Truncated CAB data.")
        _, packed, expanded = struct.unpack_from("<IHH", cab, offset)
        offset += 8
        if not 3 <= packed <= 32768 + 256 or not 1 <= expanded <= 32768 or offset + packed > len(cab):
            raise ValueError("CAB block sizes are invalid.")
        data = cab[offset:offset + packed]
        offset += packed
        if data[:2] != b"CK":
            raise ValueError("Expected an MSZIP block.")
        dictionary = bytes(output[-32768:])
        decoder = zlib.decompressobj(-15, zdict=dictionary) if dictionary else zlib.decompressobj(-15)
        decoded = decoder.decompress(data[2:], expanded + 1)
        if len(decoded) != expanded or not decoder.eof or decoder.unused_data or decoder.unconsumed_tail:
            raise ValueError("MSZIP block content does not match the CAB header.")
        output.extend(decoded)
    return output


def sdk_files(cab):
    if len(cab) < 36 or cab[:4] != b"MSCF":
        raise ValueError("Invalid WinFsp cabinet header.")
    cabinet_size, table = struct.unpack_from("<I4xI", cab, 8)
    minor, major, folders, files, flags, _, part = struct.unpack_from("<BBHHHHH", cab, 24)
    if (major, minor, folders, files, flags, part) != (1, 3, 9, 127, 0, 0) or cabinet_size != len(cab):
        raise ValueError("Unexpected pinned WinFsp cabinet structure.")
    if table != 36 + 8 * folders:
        raise ValueError("Invalid CAB file table offset.")
    folder_index = [struct.unpack_from("<IHH", cab, 36 + i * 8) for i in range(folders)]
    wanted = {}
    seen = set()
    for _ in range(files):
        if table + 16 >= len(cab):
            raise ValueError("Truncated CAB member record.")
        size, offset, folder = struct.unpack_from("<IIH", cab, table)
        stop = cab.find(b"\0", table + 16, min(len(cab), table + 16 + 256))
        if stop < 0:
            raise ValueError("Unterminated CAB member identifier.")
        name = cab[table + 16:stop].decode("ascii")
        table = stop + 1
        if name.lower() in seen:
            raise ValueError("Duplicate CAB member identifier.")
        seen.add(name.lower())
        if name not in MEMBERS:
            continue
        target, expected = MEMBERS[name]
        if size != expected or folder >= folders:
            raise ValueError("Pinned SDK member has the wrong size or folder.")
        wanted[name] = target, folder, offset, size
    if wanted.keys() != MEMBERS.keys():
        raise ValueError("Pinned SDK members are missing.")
    buffers = {}
    for _, folder, _, _ in wanted.values():
        if folder not in buffers:
            offset, blocks, compression = folder_index[folder]
            if compression != 1 or not table <= offset < len(cab) or not 1 <= blocks <= 128:
                raise ValueError("Unrecognized or oversized WinFsp CAB folder.")
            buffers[folder] = unpack_folder(cab, offset, blocks)
    output = {}
    for target, folder, offset, size in wanted.values():
        contents = buffers[folder]
        if offset + size > len(contents):
            raise ValueError("Pinned SDK member extends outside its folder.")
        output[target] = bytes(contents[offset:offset + size])
    return output


def create_private_destination(output):
    parent = output.parent
    # No output beneath a link, Windows junction, or redirected ancestor.
    for path in (parent, *parent.parents):
        details = path.lstat()
        if linked(details) or not stat.S_ISDIR(details.st_mode):
            raise ValueError("Output must have ordinary existing directory ancestors.")
    if os.name == "nt":
        import ctypes as c
        from ctypes import wintypes as wt

        # Query the existing parent owner only; no registration or ACL changes.
        adv = c.WinDLL("advapi32.dll", winmode=0x800)
        ker = c.WinDLL("kernel32.dll", winmode=0x800)
        adv.GetNamedSecurityInfoW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD,
            c.POINTER(wt.LPVOID), wt.LPVOID, wt.LPVOID, wt.LPVOID, c.POINTER(wt.LPVOID)]
        adv.GetNamedSecurityInfoW.restype = wt.DWORD
        adv.OpenProcessToken.argtypes = [wt.HANDLE, wt.DWORD, c.POINTER(wt.HANDLE)]
        adv.OpenProcessToken.restype = wt.BOOL
        adv.GetTokenInformation.argtypes = [wt.HANDLE, wt.DWORD, wt.LPVOID, wt.DWORD, c.POINTER(wt.DWORD)]
        adv.GetTokenInformation.restype = wt.BOOL
        adv.EqualSid.argtypes = [wt.LPVOID, wt.LPVOID]
        adv.EqualSid.restype = wt.BOOL
        ker.GetCurrentProcess.restype = wt.HANDLE
        ker.LocalFree.argtypes = [wt.LPVOID]
        ker.LocalFree.restype = wt.LPVOID
        ker.CloseHandle.argtypes = [wt.HANDLE]
        ker.CloseHandle.restype = wt.BOOL
        class SecurityAttributes(c.Structure):
            _fields_ = [("length", wt.DWORD), ("descriptor", wt.LPVOID), ("inherit", wt.BOOL)]

        adv.IsWellKnownSid.argtypes = [wt.LPVOID, c.c_int]
        adv.IsWellKnownSid.restype = wt.BOOL
        adv.GetAce.argtypes = [wt.LPVOID, wt.DWORD, c.POINTER(wt.LPVOID)]
        adv.GetAce.restype = wt.BOOL
        adv.ConvertSidToStringSidW.argtypes = [wt.LPVOID, c.POINTER(wt.LPWSTR)]
        adv.ConvertSidToStringSidW.restype = wt.BOOL
        adv.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes = [
            wt.LPCWSTR, wt.DWORD, c.POINTER(wt.LPVOID), c.POINTER(wt.DWORD)]
        adv.ConvertStringSecurityDescriptorToSecurityDescriptorW.restype = wt.BOOL
        ker.CreateDirectoryW.argtypes = [wt.LPCWSTR, c.POINTER(SecurityAttributes)]
        ker.CreateDirectoryW.restype = wt.BOOL
        owner, descriptor, acl, new_acl = wt.LPVOID(), wt.LPVOID(), wt.LPVOID(), wt.LPVOID()
        sid_text, token = wt.LPWSTR(), wt.HANDLE()
        try:
            if adv.GetNamedSecurityInfoW(str(parent), 1, 5, c.byref(owner), None, c.byref(acl), None, c.byref(descriptor)):
                raise ValueError("Could not verify the SDK scratch directory owner.")
            size = wt.DWORD()
            if not adv.OpenProcessToken(ker.GetCurrentProcess(), 8, c.byref(token)):
                raise ValueError("Could not identify the ordinary extraction account.")
            adv.GetTokenInformation(token, 1, None, 0, c.byref(size))
            if not 1 <= size.value <= 4096:
                raise ValueError("Could not inspect the extraction token identity.")
            buf = c.create_string_buffer(size.value)
            if not adv.GetTokenInformation(token, 1, buf, size.value, c.byref(size)):
                raise ValueError("Could not inspect the extraction token identity.")
            current_sid = c.cast(buf, c.POINTER(wt.LPVOID))[0]
            if not owner or not acl or not adv.EqualSid(owner, current_sid):
                raise ValueError("Use a scratch directory owned by the current extraction account.")
            ace_count = struct.unpack_from("<H", c.string_at(acl, 8), 4)[0]
            for index in range(ace_count):
                ace = wt.LPVOID()
                if not adv.GetAce(acl, index, c.byref(ace)):
                    raise ValueError("Could not inspect SDK scratch permissions.")
                kind, flags, ace_size = struct.unpack("<BBH", c.string_at(ace, 4))
                if flags & 8 or kind == 1:  # Inherit-only or access denied
                    continue
                if kind != 0 or ace_size < 16:
                    raise ValueError("SDK scratch has an unsupported access policy.")
                mask = struct.unpack("<I", c.string_at(ace.value + 4, 4))[0]
                sid = ace.value + 8
                if mask & 0x500D0156 and not (
                    adv.EqualSid(sid, current_sid) or adv.IsWellKnownSid(sid, 22) or adv.IsWellKnownSid(sid, 26)
                ):
                    raise ValueError("SDK scratch permits another account to change files.")
            if not adv.ConvertSidToStringSidW(current_sid, c.byref(sid_text)):
                raise ValueError("Could not encode the extraction account identity.")
            sddl = f"D:P(A;OICI;FA;;;{sid_text.value})(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"
            if not adv.ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, 1, c.byref(new_acl), None):
                raise ValueError("Could not protect the new SDK directory.")
            security = SecurityAttributes(c.sizeof(SecurityAttributes), new_acl, False)
            if not ker.CreateDirectoryW(str(output), c.byref(security)):
                raise ValueError("Could not create a new protected SDK directory; existing paths are not reused.")
        finally:
            if sid_text:
                ker.LocalFree(c.cast(sid_text, wt.LPVOID))
            if new_acl:
                ker.LocalFree(new_acl)
            if token:
                ker.CloseHandle(token)
            if descriptor:
                ker.LocalFree(descriptor)
    else:
        details = parent.stat()
        if details.st_uid != os.geteuid() or details.st_mode & 0o022:
            raise ValueError("Use a private scratch directory owned by the current extraction account.")
        output.mkdir(mode=0o700)


def extract(installer, output):
    details = installer.lstat()
    if linked(details) or not stat.S_ISREG(details.st_mode) or details.st_size != MSI_SIZE:
        raise ValueError("Input must be the regular, pinned official WinFsp MSI.")
    with installer.open("rb") as stream:
        contents = sdk_files(verified_cab(stream.read(MSI_SIZE + 1)))
    # Only after complete validation is any destination created.
    output = Path(os.path.abspath(output))
    create_private_destination(output)
    for name, data in contents.items():
        final_path = output / name  # static allowlist, never a cabinet path
        final_path.parent.mkdir(parents=True, exist_ok=True)
        if any(linked(path.lstat()) for path in final_path.parents if path.is_relative_to(output)):
            raise ValueError("Linked SDK destination refused.")
        with final_path.open("xb") as stream:
            stream.write(data)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog=f"Pinned official MSI: {MSI_URL}")
    parser.add_argument("--installer", required=True, type=Path)
    parser.add_argument("--output-directory", required=True, type=Path,
        help="Fresh SDK directory inside an existing scratch directory owned by your account")
    args = parser.parse_args()
    try:
        print(extract(args.installer, args.output_directory))
    except (OSError, ValueError, zlib.error) as error:
        parser.exit(1, f"Cannot extract pinned WinFsp SDK: {error}\n")


if __name__ == "__main__":
    main()
