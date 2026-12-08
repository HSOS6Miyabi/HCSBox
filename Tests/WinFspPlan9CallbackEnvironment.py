"""Runtime environment shared by the native WinFsp callback test runners."""
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys


def _require_callback_exports(runtime, image):
    # Inspect the export table without loading the DLL into the Python process.
    def u32(offset):
        return struct.unpack_from("<I", image, offset)[0]

    pe = u32(0x3C)
    if image[:2] != b"MZ" or image[pe:pe + 4] != b"PE\0\0" or struct.unpack_from("<H", image, pe + 4)[0] != 0x8664:
        raise RuntimeError(f"WinFsp callback runtime is not an x64 PE image: {runtime}")
    count = struct.unpack_from("<H", image, pe + 6)[0]
    optional_size = struct.unpack_from("<H", image, pe + 20)[0]
    optional = pe + 24
    if struct.unpack_from("<H", image, optional)[0] != 0x20B:
        raise RuntimeError(f"WinFsp callback runtime is not PE32+: {runtime}")
    sections = optional + optional_size

    def offset(rva):
        for index in range(count):
            section = sections + index * 40
            size, address, raw_size, raw = struct.unpack_from("<IIII", image, section + 8)
            if address <= rva < address + min(size, raw_size):
                return raw + rva - address
        raise RuntimeError(f"Invalid WinFsp runtime export RVA: {runtime}")

    exports = offset(u32(optional + 112))
    names = offset(u32(exports + 32))
    exported = set()
    for index in range(u32(exports + 24)):
        start = offset(u32(names + index * 4))
        exported.add(image[start:image.index(b"\0", start)].decode("ascii"))
    required = {
        "FspNtStatusFromWin32", "FspFileSystemAcquireDirectoryBuffer",
        "FspFileSystemDeleteDirectoryBuffer", "FspFileSystemFillDirectoryBuffer",
        "FspFileSystemReadDirectoryBuffer", "FspFileSystemReleaseDirectoryBuffer",
    }
    missing = required - exported
    if missing:
        raise RuntimeError(f"Installed WinFsp runtime {runtime} lacks callback exports: {', '.join(sorted(missing))}")


def callback_environment(executable):
    executable = pathlib.Path(executable).resolve()
    manifest = pathlib.Path(str(executable) + ".winfsp-runtime.json")
    if not manifest.is_file():
        raise RuntimeError(f"Missing WinFsp runtime manifest: {manifest}; rebuild with Tests/BuildWinFspPlan9CallbackTest.ps1")
    metadata = json.loads(manifest.read_text(encoding="utf-8"))
    runtime = pathlib.Path(metadata["RuntimeDll"])
    if not runtime.is_absolute() or runtime.name.lower() != "winfsp-x64.dll" or not runtime.is_file():
        raise RuntimeError(f"Selected WinFsp x64 runtime is unavailable: {runtime}; reinstall the pinned SDK and rebuild the fixture")
    # Windows searches these locations before the child-only PATH entry.
    search_directories = [executable.parent]
    working_directory = pathlib.Path.cwd().resolve()
    if working_directory != executable.parent:
        search_directories.append(working_directory)
    for directory in search_directories:
        shadowing_runtime = directory / runtime.name
        if shadowing_runtime.exists() or shadowing_runtime.is_symlink():
            raise RuntimeError(
                f"Refusing callback test because a DLL search directory contains a shadowing WinFsp runtime: "
                f"{shadowing_runtime}; remove or rename it, then rerun the fixture"
            )
    image = runtime.read_bytes()
    if hashlib.sha256(image).hexdigest().lower() != metadata["Sha256"].lower():
        raise RuntimeError(f"Selected WinFsp runtime changed since the fixture build: {runtime}; rebuild the fixture")
    _require_callback_exports(runtime, image)
    environment = dict(os.environ)
    # Preserve the inherited spelling: Windows environment keys are case insensitive.
    path_key = next((key for key in environment if key.upper() == "PATH"), "PATH")
    environment[path_key] = str(runtime.parent) + os.pathsep + environment.get(path_key, "")
    return environment


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit("usage: WinFspPlan9CallbackEnvironment.py <callback-executable> [arguments ...]")
    executable = pathlib.Path(sys.argv[1]).resolve()
    result = subprocess.run([str(executable), *sys.argv[2:]], env=callback_environment(executable))
    raise SystemExit(result.returncode)
