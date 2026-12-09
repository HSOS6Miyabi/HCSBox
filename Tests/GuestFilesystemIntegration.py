"""Exercise the guest 9P server through the production WinFsp client.

All exports are private temporary directories. The server only listens on an
ephemeral loopback TCP port selected by its test-only command line option.
"""
import argparse
import ctypes
import hashlib
import json
import os
import pathlib
import signal
import subprocess
import tempfile
import time
import uuid

from WinFspPlan9Integration import kernel

kernel.SetFilePointerEx.argtypes = [ctypes.c_void_p, ctypes.c_longlong,
                                    ctypes.POINTER(ctypes.c_longlong), ctypes.c_uint32]
kernel.SetFilePointerEx.restype = ctypes.c_int
kernel.SetEndOfFile.argtypes = [ctypes.c_void_p]
kernel.SetEndOfFile.restype = ctypes.c_int
kernel.FlushFileBuffers.argtypes = [ctypes.c_void_p]
kernel.FlushFileBuffers.restype = ctypes.c_int

CREATE_NEW_PROCESS_GROUP = 0x00000200
STARTF_USESHOWWINDOW = 0x00000001
SW_HIDE = 0
ACTIVE_SERVERS = []

advapi = ctypes.WinDLL("advapi32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
kernel32.GetCurrentProcess.restype = ctypes.c_void_p
kernel32.LocalFree.argtypes = [ctypes.c_void_p]
kernel32.LocalFree.restype = ctypes.c_void_p
kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
advapi.OpenProcessToken.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
advapi.GetTokenInformation.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p,
                                       ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32)]
advapi.ConvertSidToStringSidW.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_wchar_p)]
advapi.GetNamedSecurityInfoW.argtypes = [ctypes.c_wchar_p, ctypes.c_int, ctypes.c_uint32,
                                         ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                         ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW.argtypes = [
    ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
    ctypes.POINTER(ctypes.c_wchar_p), ctypes.POINTER(ctypes.c_uint32)]
advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes = [
    ctypes.c_wchar_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p),
    ctypes.POINTER(ctypes.c_uint32)]
advapi.ConvertStringSidToSidW.argtypes = [ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_void_p)]
advapi.GetSecurityDescriptorDacl.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int),
                                            ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_int)]
advapi.GetAce.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
advapi.IsValidSid.argtypes = [ctypes.c_void_p]
advapi.GetLengthSid.argtypes = [ctypes.c_void_p]
advapi.GetLengthSid.restype = ctypes.c_uint32
advapi.EqualSid.argtypes = [ctypes.c_void_p, ctypes.c_void_p]


class AclHeader(ctypes.Structure):
    _fields_ = [("revision", ctypes.c_ubyte), ("reserved", ctypes.c_ubyte),
                ("size", ctypes.c_uint16), ("count", ctypes.c_uint16),
                ("reserved2", ctypes.c_uint16)]


class AllowAceHeader(ctypes.Structure):
    _fields_ = [("type", ctypes.c_ubyte), ("flags", ctypes.c_ubyte),
                ("size", ctypes.c_uint16), ("mask", ctypes.c_uint32)]


def current_user_sid():
    token = ctypes.c_void_p()
    if not advapi.OpenProcessToken(kernel32.GetCurrentProcess(), 0x0008, ctypes.byref(token)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        needed = ctypes.c_uint32()
        advapi.GetTokenInformation(token, 1, None, 0, ctypes.byref(needed))
        buffer = ctypes.create_string_buffer(needed.value)
        if not advapi.GetTokenInformation(token, 1, buffer, needed.value, ctypes.byref(needed)):
            raise ctypes.WinError(ctypes.get_last_error())
        sid = ctypes.c_void_p.from_buffer(buffer).value
        text = ctypes.c_wchar_p()
        if not advapi.ConvertSidToStringSidW(sid, ctypes.byref(text)):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            return text.value
        finally:
            kernel32.LocalFree(text)
    finally:
        kernel32.CloseHandle(token)


def path_sddl(path):
    descriptor = ctypes.c_void_p()
    result = advapi.GetNamedSecurityInfoW(str(path), 1, 0x00000004,
                                          None, None, None, None,
                                          ctypes.byref(descriptor))
    if result:
        raise OSError(result, f"GetNamedSecurityInfoW failed for {path}")
    try:
        sddl = ctypes.c_wchar_p()
        length = ctypes.c_uint32()
        if not advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW(
                descriptor, 1, 0x00000004, ctypes.byref(sddl), ctypes.byref(length)):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            return sddl.value
        finally:
            kernel32.LocalFree(sddl)
    finally:
        kernel32.LocalFree(descriptor)


def assert_caller_acl(path, writable, sid):
    return assert_caller_acl_text(path_sddl(path), path, writable, sid)


def assert_caller_acl_text(sddl, path, writable, sid):
    # Windows may render the exact caller SID as an SDDL alias (e.g. LA for
    # the local Administrator). Resolve with Windows, then compare binary SIDs;
    # accepting an alias by spelling alone would allow the wrong account.
    descriptor = ctypes.c_void_p()
    caller = ctypes.c_void_p()
    system = ctypes.c_void_p()
    try:
        if not advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl, 1, ctypes.byref(descriptor), None):
            raise ctypes.WinError(ctypes.get_last_error())
        for text, target in ((sid, caller), ("S-1-5-18", system)):
            if not advapi.ConvertStringSidToSidW(text, ctypes.byref(target)):
                raise ctypes.WinError(ctypes.get_last_error())
        present, defaulted = ctypes.c_int(), ctypes.c_int()
        dacl = ctypes.c_void_p()
        if not advapi.GetSecurityDescriptorDacl(
                descriptor, ctypes.byref(present), ctypes.byref(dacl), ctypes.byref(defaulted)):
            raise ctypes.WinError(ctypes.get_last_error())
        if not present.value or not dacl.value:
            raise AssertionError(f"Missing ACL for {path}: {sddl}")
        header = AclHeader.from_address(dacl.value)
        if header.count != 2:
            raise AssertionError(f"Unexpected ACL trustee count for {path}: {sddl}")
        seen = set()
        for index in range(header.count):
            ace = ctypes.c_void_p()
            if not advapi.GetAce(dacl, index, ctypes.byref(ace)):
                raise ctypes.WinError(ctypes.get_last_error())
            entry = AllowAceHeader.from_address(ace.value)
            if entry.type != 0 or entry.flags != 0 or entry.size < 16:
                raise AssertionError(f"Unexpected ACL ACE for {path}: {sddl}")
            trustee = ctypes.c_void_p(ace.value + ctypes.sizeof(AllowAceHeader))
            if (not advapi.IsValidSid(trustee)
                    or advapi.GetLengthSid(trustee) != entry.size - ctypes.sizeof(AllowAceHeader)):
                raise AssertionError(f"Invalid ACL SID for {path}: {sddl}")
            if advapi.EqualSid(trustee, system):
                name, mask = "SYSTEM", 0x1f01ff
            elif advapi.EqualSid(trustee, caller):
                name, mask = "caller", 0x1f01ff if writable else 0x1200a9
            else:
                raise AssertionError(f"Unexpected ACL trustee for {path}: {sddl}")
            if name in seen or entry.mask != mask:
                raise AssertionError(f"Unexpected {name} ACL rights or duplicate for {path}: {sddl}")
            seen.add(name)
        if seen != {"SYSTEM", "caller"}:
            raise AssertionError(f"Missing expected ACL trustee for {path}: {sddl}")
        return sddl
    finally:
        for allocation in (system, caller, descriptor):
            if allocation.value:
                kernel32.LocalFree(allocation)


def hidden_startup():
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= STARTF_USESHOWWINDOW
    startup.wShowWindow = SW_HIDE
    return startup


def write_initial_export(root):
    root.mkdir(parents=True, exist_ok=True)
    (root / "hello.txt").write_bytes(b"Hello guest 9P")
    (root / "Unicode-世界.txt").write_bytes("UTF-8 世界".encode("utf-8"))
    (root / "comma,semicolon;.txt").write_bytes(b"punctuation")
    (root / "tilde~name.txt").write_bytes(b"escaped tilde")
    nested = root / "existing" / "child"
    nested.mkdir(parents=True)
    (nested / "nested.txt").write_bytes(b"nested file")
    large = os.urandom(8 * 1024 * 1024 + 193)
    (root / "large.bin").write_bytes(large)
    escaped = [("tilde~7Ename.txt", b"escaped tilde")]
    conditional = []
    unavailable = []
    # Windows normally trims trailing spaces/periods. Try the extended path
    # namespace in this disposable export so Linux-style names are covered
    # when the underlying volume permits them.
    for name, visible in (("linux-trailing.", "linux-trailing~2E"),
                          ("linux-space ", "linux-space~20")):
        extended = "\\\\?\\" + str(root).rstrip("\\") + "\\" + name
        try:
            with open(extended, "wb") as stream:
                stream.write(("escaped " + name).encode("utf-8"))
            conditional.append((visible, ("escaped " + name).encode("utf-8")))
        except OSError as error:
            unavailable.append({"name": name, "reason": str(error)})
    return large, escaped, conditional, unavailable


def start_server(executable, root, writable, log_path):
    command = [executable, "-root", str(root), "-test-tcp", "127.0.0.1:0"]
    if writable:
        command.append("-allow-write")
    log = log_path.open("wb")
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=log, text=True,
                               encoding="utf-8", errors="replace",
                               creationflags=CREATE_NEW_PROCESS_GROUP | 0x00000010,
                               startupinfo=hidden_startup())
    try:
        line = process.stdout.readline()
        if not line:
            raise RuntimeError("Guest server exited before publishing its loopback address")
        ready = json.loads(line)
        if ready.get("Protocol") != "9P2000.L" or ready.get("ReadOnly") != (not writable):
            raise AssertionError(f"Unexpected guest server readiness record: {ready}")
        host, port = ready["Address"].rsplit(":", 1)
        if host != "127.0.0.1" or not 0 < int(port) < 65536:
            raise AssertionError(f"Guest server did not bind an ephemeral IPv4 loopback port: {ready}")
        ACTIVE_SERVERS.append((process, log))
        return process, log, int(port)
    except Exception:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=10)
        log.close()
        raise


def stop_server(process, log):
    if process.poll() is None:
        try:
            # The helper console is created hidden so Go can receive its normal
            # interrupt signal without leaving a visible terminal window.
            kernel.FreeConsole()
            if not kernel.AttachConsole(process.pid):
                raise ctypes.WinError(ctypes.get_last_error())
            kernel.SetConsoleCtrlHandler(None, True)
            try:
                if not kernel.GenerateConsoleCtrlEvent(signal.CTRL_BREAK_EVENT, process.pid):
                    raise ctypes.WinError(ctypes.get_last_error())
            finally:
                kernel.FreeConsole()
                kernel.SetConsoleCtrlHandler(None, False)
            code = process.wait(timeout=15)
        except Exception as error:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
            log.close()
            raise RuntimeError(f"Guest server did not stop cleanly on Ctrl-Break: {error}") from error
    else:
        code = process.returncode
    log.close()
    if process.stdout:
        process.stdout.close()
    ACTIVE_SERVERS[:] = [(p, f) for p, f in ACTIVE_SERVERS if p is not process]
    if code != 0:
        raise AssertionError(f"Guest server exited with {code}")


class ClientMount:
    def __init__(self, executable, port, mount, readonly=False, alias=None, all_users=False,
                 native_server=None, trace_protocol=False):
        self.executable = executable
        self.port = port
        self.mount = pathlib.Path(mount)
        self.mount_arg = str(self.mount)
        self.readonly = readonly
        self.alias = alias
        self.all_users = all_users
        self.native_server = native_server
        self.trace_protocol = trace_protocol
        self.event_name = "Local\\NanaBox.GuestFilesystem." + uuid.uuid4().hex
        self.stop_event = kernel.CreateEventW(None, 0, 0, self.event_name)
        self.busy_event = kernel.CreateEventW(None, 0, 0, self.event_name + ".Busy")
        if not self.stop_event or not self.busy_event:
            raise ctypes.WinError(ctypes.get_last_error())
        self.log_path = None
        self.log_file = None
        self.process = None

    def start(self, log_path):
        self.log_path = pathlib.Path(log_path)
        self.log_file = self.log_path.open("wb")
        command = [self.executable, "--test-loopback", str(self.port), "root",
                   self.mount_arg, "--stop-event", self.event_name,
                   "--busy-event", self.event_name + ".Busy"]
        if self.readonly:
            command.append("--read-only")
        if self.alias:
            command.extend(["--volume-prefix", self.alias])
        if self.native_server:
            command.extend(["--test-native-unc", self.native_server])
        if self.trace_protocol:
            command.append("--trace-protocol")
        if self.all_users:
            command.append("--all-users")
        self.process = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                        stdout=self.log_file, stderr=subprocess.STDOUT,
                                        creationflags=0x08000000)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"WinFsp client exited {self.process.returncode}: {self.read_log()}")
            if (self.mount / "hello.txt").exists():
                return
            time.sleep(0.1)
        raise TimeoutError(f"WinFsp mount did not become ready: {self.read_log()}")

    def read_log(self):
        if self.log_file:
            self.log_file.flush()
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    def close(self):
        if self.process and self.process.poll() is None:
            kernel.SetEvent(self.stop_event)
            try:
                code = self.process.wait(timeout=25)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=10)
                raise AssertionError("WinFsp client did not unmount after its private stop event")
            if code != 0:
                raise AssertionError(f"WinFsp client exit={code}: {self.read_log()}")
        if self.log_file:
            self.log_file.close()
        for handle in (self.stop_event, self.busy_event):
            if handle:
                kernel.CloseHandle(handle)


def win32_set_eof(path, length):
    invalid_handle = ctypes.c_void_p(-1).value
    handle = kernel.CreateFileW(str(path), 0xC0000000, 0x7, None, 3, 0x80, None)
    if handle == invalid_handle:
        return {"open": False, "open_error": ctypes.get_last_error()}
    result = {"open": True}
    try:
        distance = ctypes.c_longlong(length)
        position = ctypes.c_longlong()
        ctypes.set_last_error(0)
        result["set_pointer"] = bool(kernel.SetFilePointerEx(
            handle, distance, ctypes.byref(position), 0))
        result["set_pointer_error"] = ctypes.get_last_error()
        result["position"] = position.value
        if not result["set_pointer"]:
            return result
        ctypes.set_last_error(0)
        result["set_eof"] = bool(kernel.SetEndOfFile(handle))
        result["set_eof_error"] = ctypes.get_last_error()
        ctypes.set_last_error(0)
        result["flush"] = bool(kernel.FlushFileBuffers(handle))
        result["flush_error"] = ctypes.get_last_error()
        return result
    finally:
        kernel.CloseHandle(handle)


def free_drive_mountpoint():
    used = kernel.GetLogicalDrives()
    for code in range(ord("Z"), ord("C"), -1):
        if not used & (1 << (code - ord("A"))):
            return code, pathlib.Path(chr(code) + ":\\"), chr(code) + ":"
    raise RuntimeError("No free drive letter for the UNC alias fixture")


def assert_readonly_server(server_exe, client_exe, output, temp_root, state):
    export = temp_root / "readonly-export"
    expected_large, escaped, conditional, unavailable = write_initial_export(export)
    process, log, port = start_server(server_exe, export, False, output / "server-readonly.log")
    mount = temp_root / "readonly-mount"
    client = ClientMount(client_exe, port, mount)
    try:
        client.start(output / "client-readonly.log")
        # The real guest server closes idle 9P connections after 30 seconds.
        # Verify the WinFsp consumer's periodic metadata request keeps this
        # loopback mount alive without any user I/O.
        idle_seconds = 35
        time.sleep(idle_seconds)
        if process.poll() is not None:
            raise AssertionError(f"Read-only 9P server exited during an idle mount: {process.returncode}")
        assert (mount / "hello.txt").read_bytes() == b"Hello guest 9P"
        state["idle_mount_keepalive"] = {"quiet_seconds": idle_seconds, "read_after_idle": True}
        assert (mount / "hello.txt").read_bytes() == b"Hello guest 9P"
        assert (mount / "Unicode-世界.txt").read_bytes() == (export / "Unicode-世界.txt").read_bytes()
        assert (mount / "comma,semicolon;.txt").read_bytes() == b"punctuation"
        for visible, content in escaped:
            assert (mount / visible).read_bytes() == content
        mounted_names = set(os.listdir(mount))
        conditional_missing = [name for name, _ in conditional if name not in mounted_names]
        for visible, content in conditional:
            if visible in mounted_names:
                assert (mount / visible).read_bytes() == content
        if conditional_missing:
            unavailable.append({"names": conditional_missing,
                                "reason": "Extended Windows names were created in the private export but not exposed by this Windows-hosted server fixture."})
        mounted_large = (mount / "large.bin").read_bytes()
        assert hashlib.sha256(mounted_large).digest() == hashlib.sha256(expected_large).digest()
        assert len(mounted_large) == len(expected_large)
        try:
            (mount / "denied.txt").write_bytes(b"must be denied")
        except OSError:
            pass
        else:
            raise AssertionError("Default read-only guest export accepted create/write")
        assert not (export / "denied.txt").exists()
        try:
            with (mount / "hello.txt").open("r+b") as stream:
                stream.write(b"bad")
        except OSError:
            pass
        else:
            raise AssertionError("Default read-only guest export accepted overwrite")
        assert (export / "hello.txt").read_bytes() == b"Hello guest 9P"
        assert not (export / "existing" / "newdir").exists()
        state["readonly"] = {"initial_files": 5 + len(escaped) + len(conditional), "escaped_names": [x[0] for x in escaped],
                             "conditional_linux_style_names": [x[0] for x in conditional],
                             "escaped_name_unavailable": unavailable,
                             "large_sha256": hashlib.sha256(mounted_large).hexdigest(),
                             "write_create_denied": True, "write_overwrite_denied": True}
    finally:
        client.close()
    deadline = time.monotonic() + 10
    while mount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if mount.exists():
        raise AssertionError("Directory mountpoint remained after WinFsp client unmount")

    # The same live server must accept a fresh client after the previous 9P
    # connection and WinFsp mount have closed.
    remount = temp_root / "readonly-remount"
    second = ClientMount(client_exe, port, remount)
    try:
        second.start(output / "client-readonly-remount.log")
        assert (remount / "large.bin").read_bytes() == expected_large
        state["readonly"]["remount_after_disconnect"] = True
    finally:
        second.close()
    deadline = time.monotonic() + 10
    while remount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if remount.exists():
        raise AssertionError("Second mountpoint remained after unmount")
    stop_server(process, log)
    state["readonly"]["server_shutdown_exit"] = 0


def assert_rw_server(server_exe, client_exe, output, temp_root, state):
    export = temp_root / "rw-export"
    expected_large, escaped, conditional, unavailable = write_initial_export(export)
    process, log, port = start_server(server_exe, export, True, output / "server-rw.log")
    mount = temp_root / "rw-mount"
    client = ClientMount(client_exe, port, mount)
    try:
        client.start(output / "client-rw.log")
        large = mount / "large.bin"
        assert hashlib.sha256(large.read_bytes()).digest() == hashlib.sha256(expected_large).digest()
        for visible, content in escaped:
            assert (mount / visible).read_bytes() == content
        mounted_names = set(os.listdir(mount))
        conditional_missing = [name for name, _ in conditional if name not in mounted_names]
        for visible, content in conditional:
            if visible in mounted_names:
                assert (mount / visible).read_bytes() == content
        if conditional_missing:
            unavailable.append({"names": conditional_missing,
                                "reason": "Extended Windows names were created in the private export but not exposed by this Windows-hosted server fixture."})
        patched = bytearray(expected_large)
        with large.open("r+b") as stream:
            for offset, data in ((317, b"offset-zero-ish"), (1024 * 1024 + 7, bytes(range(251))),
                                 (len(patched) - 900, b"tail-check")):
                stream.seek(offset)
                stream.write(data)
                patched[offset:offset + len(data)] = data
            stream.flush()
            os.fsync(stream.fileno())
            target_size = 5 * 1024 * 1024 + 29
            stream.truncate(target_size)
            del patched[target_size:]
        assert hashlib.sha256(large.read_bytes()).digest() == hashlib.sha256(patched).digest()
        assert hashlib.sha256((export / "large.bin").read_bytes()).digest() == hashlib.sha256(patched).digest()

        folder = mount / "created"
        folder.mkdir()
        file = folder / "é-世界.txt"
        file.write_bytes(b"created through WinFsp")
        renamed = folder / "renamed.txt"
        file.rename(renamed)
        assert renamed.read_bytes() == b"created through WinFsp"
        assert (export / "created" / "renamed.txt").read_bytes() == b"created through WinFsp"
        renamed.unlink()
        folder.rmdir()
        empty_dir_removed = not (export / "created").exists()
        if not empty_dir_removed:
            state.setdefault("issues", []).append({
                "case": "empty directory removal",
                "export_path": str(export / "created"),
                "remains_after_rmdir": True,
                "remaining_entries": [p.name for p in (export / "created").iterdir()],
            })

        truncate = mount / "truncate-me.bin"
        truncate.write_bytes(b"0123456789" * 100)
        with truncate.open("r+b") as stream:
            stream.seek(13)
            stream.write(b"XYZ")
            stream.truncate(29)
        expected = bytearray(b"0123456789" * 100)
        expected[13:16] = b"XYZ"
        del expected[29:]
        assert truncate.read_bytes() == expected
        assert (export / "truncate-me.bin").read_bytes() == expected
        truncate.unlink()
        assert not (export / "truncate-me.bin").exists()
        state["rw"] = {"large_bytes": len(patched), "large_sha256": hashlib.sha256(patched).hexdigest(),
                       "random_offset_writes": 3, "truncate": True, "mkdir_rename_delete": True,
                       "unicode_filename": True, "escaped_names": [x[0] for x in escaped],
                       "conditional_linux_style_names": [x[0] for x in conditional],
                       "escaped_name_unavailable": unavailable,
                       "empty_directory_removed": empty_dir_removed}
    finally:
        client.close()
    deadline = time.monotonic() + 10
    while mount.exists() and time.monotonic() < deadline:
        time.sleep(0.1)
    if mount.exists():
        raise AssertionError("Writable mountpoint remained after unmount")
    stop_server(process, log)
    state["rw"]["server_shutdown_exit"] = 0


def assert_unc_alias(server_exe, client_exe, output, temp_root, state, writable,
                     client_readonly=False, all_users=False):
    label = ("unc-rw" if writable else "unc-readonly") + ("-client-ro" if client_readonly else "-client-rw")
    if all_users:
        label += "-all-users"
    alias = "NanaBoxTest-" + uuid.uuid4().hex
    export = temp_root / (label + "-export")
    write_initial_export(export)
    process, log, port = start_server(server_exe, export, writable, output / (label + "-server.log"))
    code, mount, mount_arg = free_drive_mountpoint()
    client = ClientMount(client_exe, port, mount, readonly=client_readonly,
                         alias=alias, all_users=all_users)
    sid = current_user_sid()
    # ClientMount normally passes its mount path. The network provider requires
    # the bare drive letter while Python accesses the corresponding drive root.
    client.mount_arg = mount_arg
    try:
        client.start(output / (label + "-client.log"))
        share = pathlib.Path("\\\\vm$\\" + alias)
        descriptors = {"drive_root": path_sddl(mount),
                       "drive_file": path_sddl(mount / "hello.txt"),
                       "unc_root": path_sddl(share),
                       "unc_file": path_sddl(share / "hello.txt")}
        for object_path, sddl in descriptors.items():
            if all_users:
                trustees = __import__("re").findall(r"\(A;[^;]*;[^;]*;;;([^)]*)\)", sddl)
                if set(trustees) != {"SY", "BA", "BU"}:
                    raise AssertionError(f"Explicit --all-users trustees changed for {object_path}: {sddl}")
                expected = "0x1200a9" if client_readonly else "0x1301bf"
                if f"(A;;;{expected};;;BU)" in sddl or f"(A;;{expected};;;BU)" not in sddl:
                    raise AssertionError(f"Explicit --all-users rights changed for {object_path}: {sddl}")
            else:
                assert_caller_acl_text(sddl, object_path, not client_readonly, sid)
        assert (share / "hello.txt").read_bytes() == (mount / "hello.txt").read_bytes()
        assert (share / "Unicode-世界.txt").read_bytes() == (mount / "Unicode-世界.txt").read_bytes()
        if writable and not client_readonly:
            from_unc = share / "from-unc.txt"
            from_unc.write_bytes(b"UNC to drive")
            assert (mount / "from-unc.txt").read_bytes() == b"UNC to drive"
            from_drive = mount / "from-drive.txt"
            from_drive.write_bytes(b"drive to UNC")
            assert (share / "from-drive.txt").read_bytes() == b"drive to UNC"
            assert (export / "from-unc.txt").read_bytes() == b"UNC to drive"
            assert (export / "from-drive.txt").read_bytes() == b"drive to UNC"
        elif not writable and not client_readonly:
            try:
                (share / "denied-by-unc.txt").write_bytes(b"must be denied")
            except OSError:
                pass
            else:
                raise AssertionError("Default read-only guest server accepted a UNC write")
            assert not (export / "denied-by-unc.txt").exists()
            assert (mount / "hello.txt").read_bytes() == b"Hello guest 9P"
        else:
            assert (share / "hello.txt").read_bytes() == b"Hello guest 9P"
        state[label] = {"mount_drive": chr(code), "unc": "\\\\vm$\\" + alias,
                        "bidirectional_visibility": writable and not client_readonly,
                        "server_readonly_write_denied": not writable and not client_readonly,
                        "client_readonly": client_readonly, "explicit_all_users": all_users,
                        "caller_sid": sid, "security_descriptors": descriptors,
                        "acl_trustees": (["SY", "BA", "BU"] if all_users else ["SY", sid]),
                        "broad_trustees_absent": not all_users,
                        "acl_policy_verified": True}
    finally:
        client.close()
    stop_server(process, log)


def assert_isolated_native_unc(server_exe, client_exe, output, temp_root, state, rw_only=False):
    caller_sid = current_user_sid()
    for writable in ((True,) if rw_only else (False, True)):
        label = "isolated-native-unc-" + ("rw" if writable else "ro")
        export = temp_root / (label + "-export")
        export.mkdir(parents=True, exist_ok=False)
        (export / "hello.txt").write_bytes(b"Hello isolated native UNC")
        (export / "Unicode-世界.txt").write_bytes("UTF-8 世界".encode("utf-8"))
        process, log, port = start_server(server_exe, export, writable,
                                          output / (label + "-server.log"))
        server_prefix = "hbtest-" + uuid.uuid4().hex[:8]
        alias = "NanaBoxTest-" + uuid.uuid4().hex
        share = pathlib.Path("\\\\" + server_prefix + "\\" + alias)
        client = ClientMount(client_exe, port, share, readonly=not writable, alias=alias,
                             native_server=server_prefix, trace_protocol=True)
        client.mount_arg = "*"
        try:
            client.start(output / (label + "-client.log"))
            assert (share / "hello.txt").read_bytes() == b"Hello isolated native UNC"
            assert (share / "Unicode-世界.txt").read_bytes() == (export / "Unicode-世界.txt").read_bytes()
            descriptors = {"unc_root": path_sddl(share),
                           "unc_file": path_sddl(share / "hello.txt")}
            for object_path, sddl in descriptors.items():
                assert_caller_acl_text(sddl, object_path, writable, caller_sid)
            if writable:
                payload = b"written through isolated native UNC"
                (share / "from-unc.txt").write_bytes(payload)
                assert (export / "from-unc.txt").read_bytes() == payload
                folder = share / "created"
                folder.mkdir()
                backing_folder = export / "created"
                assert backing_folder.is_dir()

                unicode_file = folder / "世界.txt"
                unicode_payload = "UTF-8 native UNC 世界".encode("utf-8")
                unicode_file.write_bytes(unicode_payload)
                assert (backing_folder / "世界.txt").read_bytes() == unicode_payload

                renamed_file = folder / "renamed.txt"
                unicode_file.rename(renamed_file)
                assert not (backing_folder / "世界.txt").exists()
                assert (backing_folder / "renamed.txt").read_bytes() == unicode_payload

                seek_file = folder / "seek.bin"
                with seek_file.open("w+b") as stream:
                    stream.write(b"abcdefghij")
                    stream.flush()
                    assert (backing_folder / "seek.bin").read_bytes() == b"abcdefghij"
                    stream.seek(3)
                    stream.write(b"XYZ")
                    stream.flush()
                    assert (backing_folder / "seek.bin").read_bytes() == b"abcXYZghij"
                    python_truncate = {"success": True}
                    try:
                        stream.truncate(7)
                    except OSError as error:
                        python_truncate = {"success": False, "errno": error.errno,
                                           "winerror": getattr(error, "winerror", None),
                                           "message": str(error)}
                python_truncate["backing_length_after"] = len((backing_folder / "seek.bin").read_bytes())
                win32_truncate = win32_set_eof(seek_file, 7)
                backing_after = (backing_folder / "seek.bin").read_bytes()
                unc_after = seek_file.read_bytes()
                win32_truncate["backing_length_after"] = len(backing_after)
                win32_truncate["backing_hex_after"] = backing_after.hex()
                win32_truncate["unc_length_after"] = len(unc_after)
                win32_truncate["unc_hex_after"] = unc_after.hex()
                seek_payload = b"abcXYZg"
                state[label] = {"python_truncate": python_truncate,
                                "win32_set_eof": win32_truncate,
                                "expected_truncate_hex": seek_payload.hex()}
                if unc_after != seek_payload or backing_after != seek_payload:
                    state.setdefault("issues", []).append(
                        "The 7-byte truncate result did not match the expected flushed contents.")
                if not python_truncate["success"]:
                    state.setdefault("issues", []).append(
                        "Python file.truncate failed after the server accepted SetFileSize; Win32 direct-call results captured.")

                renamed_file.unlink()
                seek_file.unlink()
                folder.rmdir()
                assert not (backing_folder / "renamed.txt").exists()
                assert not (backing_folder / "seek.bin").exists()
                if backing_folder.exists():
                    state.setdefault("issues", []).append(
                        "The backing directory remained after UNC rmdir.")
            else:
                try:
                    (share / "denied.txt").write_bytes(b"server must reject this")
                except OSError:
                    pass
                else:
                    raise AssertionError("Read-only loopback server accepted an isolated native UNC write")
                assert not (export / "denied.txt").exists()
            state.setdefault(label, {}).update({
                "server_prefix": server_prefix,
                "alias": alias,
                "unc": "\\\\" + server_prefix + "\\" + alias,
                "transport": "127.0.0.1 ephemeral TCP test server",
                "server_read_only": not writable,
                "client_read_only": not writable,
                "unc_read": True,
                "unc_write_verified": writable,
                "write_denied": not writable,
                "create_directory": writable,
                "create_unicode_file": writable,
                "rename_file": writable,
                "seek_write_truncate": writable,
                "python_truncate": python_truncate if writable else None,
                "win32_set_eof": win32_truncate if writable else None,
                "delete_files_and_directory": writable,
                "caller_sid": caller_sid,
                "security_descriptors": descriptors,
                "acl_policy_verified": True,
            })
        finally:
            client.close()
        stop_server(process, log)


def assert_isolated_native_unc_truncate(server_exe, client_exe, output, temp_root, state):
    """Reproduce only WinFsp's truncate callback on the private loopback UNC."""
    label = "isolated-native-unc-truncate"
    export = temp_root / (label + "-export")
    export.mkdir(parents=True, exist_ok=False)
    seed = b"abcdefghij"
    (export / "truncate.bin").write_bytes(seed)
    (export / "hello.txt").write_bytes(b"startup")
    process, log, port = start_server(server_exe, export, True,
                                      output / (label + "-server.log"))
    server_prefix = "hbtest-" + uuid.uuid4().hex[:8]
    alias = "NanaBoxTest-" + uuid.uuid4().hex
    share = pathlib.Path("\\\\" + server_prefix + "\\" + alias)
    client = ClientMount(client_exe, port, share, readonly=False, alias=alias,
                         native_server=server_prefix, trace_protocol=True)
    client.mount_arg = "*"
    try:
        client.start(output / (label + "-client.log"))
        with (share / "truncate.bin").open("r+b") as stream:
            stream.seek(3)
            stream.write(b"XYZ")
            stream.flush()
            stream.truncate(7)
            stream.flush()
        expected = b"abcXYZg"
        backing = (export / "truncate.bin").read_bytes()
        state[label] = {
            "server_prefix": server_prefix,
            "alias": alias,
            "unc": "\\\\" + server_prefix + "\\" + alias,
            "transport": "127.0.0.1 ephemeral TCP test server",
            "truncate_succeeded": True,
            "backing_length": len(backing),
            "backing_hex": backing.hex(),
            "expected_hex": expected.hex(),
            "callback_log": client.read_log(),
        }
        if backing != expected:
            state.setdefault("issues", []).append(
                "The isolated UNC truncate result did not match its flushed contents.")
    finally:
        state.setdefault(label, {}).setdefault("callback_log", client.read_log())
        client.close()
        stop_server(process, log)


def assert_isolated_native_unc_empty_directory_delete(server_exe, client_exe, output, temp_root, state):
    """Exercise only mkdir/rmdir of an empty directory through native UNC."""
    label = "isolated-native-unc-empty-directory-delete"
    export = temp_root / (label + "-export")
    export.mkdir(parents=True, exist_ok=False)
    (export / "hello.txt").write_bytes(b"startup")
    process, log, port = start_server(server_exe, export, True,
                                      output / (label + "-server.log"))
    server_prefix = "hbtest-" + uuid.uuid4().hex[:8]
    alias = "NanaBoxTest-" + uuid.uuid4().hex
    share = pathlib.Path("\\\\" + server_prefix + "\\" + alias)
    client = ClientMount(client_exe, port, share, readonly=False, alias=alias,
                         native_server=server_prefix, trace_protocol=True)
    client.mount_arg = "*"
    backing = export / "empty"
    unc = share / "empty"
    try:
        client.start(output / (label + "-client.log"))
        unc.mkdir()
        created_on_export = backing.is_dir()
        if not created_on_export:
            raise AssertionError("UNC mkdir did not create the empty export directory")
        unc.rmdir()
        exists_after_rmdir = backing.exists()
        deadline = time.monotonic() + 2.0
        while backing.exists() and time.monotonic() < deadline:
            time.sleep(0.05)
        exists_after_bounded_wait = backing.exists()
        callback_log = client.read_log()
    finally:
        client.close()
        exists_after_client_close = backing.exists()
        stop_server(process, log)
    exists_after_server_stop = backing.exists()
    state[label] = {
        "server_prefix": server_prefix,
        "alias": alias,
        "unc": "\\\\" + server_prefix + "\\" + alias,
        "transport": "127.0.0.1 ephemeral TCP test server",
        "mkdir_created_backing_directory": created_on_export,
        "rmdir_backing_entry_existed_immediately": exists_after_rmdir,
        "rmdir_backing_entry_existed_after_bounded_2s_wait": exists_after_bounded_wait,
        "rmdir_backing_entry_existed_after_client_close": exists_after_client_close,
        "rmdir_backing_entry_existed_after_server_stop": exists_after_server_stop,
        "callback_log": callback_log,
    }
    if exists_after_bounded_wait or exists_after_client_close or exists_after_server_stop:
        state.setdefault("issues", []).append(
            "Native UNC rmdir did not remove the empty directory from its private export.")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("server")
    parser.add_argument("client")
    parser.add_argument("--output-directory", required=True)
    isolated_group = parser.add_mutually_exclusive_group()
    isolated_group.add_argument("--isolated-native-unc", action="store_true",
                        help="run only the read/write loopback test on a private native UNC prefix")
    isolated_group.add_argument("--isolated-native-unc-rw-only", action="store_true",
                        help="run only the writable private native UNC diagnostic")
    isolated_group.add_argument("--isolated-native-unc-truncate-only", action="store_true",
                        help="run only the private loopback UNC truncate regression")
    isolated_group.add_argument("--isolated-native-unc-empty-directory-delete-only", action="store_true",
                        help="run only the private loopback empty-directory delete regression")
    args = parser.parse_args()
    server_exe = str(pathlib.Path(args.server).resolve())
    client_exe = str(pathlib.Path(args.client).resolve())
    output = pathlib.Path(args.output_directory).resolve()
    output.mkdir(parents=True, exist_ok=True)
    state = {"server": server_exe, "client": client_exe,
             "safety": "temporary exports; loopback transport; private native UNC prefix; no VM/HCS", "success": False}
    temp_root = pathlib.Path(tempfile.mkdtemp(prefix="NanaBoxGuest9P-", dir=output))
    state["temporary_export_root"] = str(temp_root)
    try:
        if args.isolated_native_unc_empty_directory_delete_only:
            assert_isolated_native_unc_empty_directory_delete(server_exe, client_exe, output, temp_root, state)
        elif args.isolated_native_unc_truncate_only:
            assert_isolated_native_unc_truncate(server_exe, client_exe, output, temp_root, state)
        elif args.isolated_native_unc or args.isolated_native_unc_rw_only:
            assert_isolated_native_unc(server_exe, client_exe, output, temp_root, state,
                                       rw_only=args.isolated_native_unc_rw_only)
        else:
            assert_readonly_server(server_exe, client_exe, output, temp_root, state)
            assert_rw_server(server_exe, client_exe, output, temp_root, state)
            assert_unc_alias(server_exe, client_exe, output, temp_root, state, False, True)
            assert_unc_alias(server_exe, client_exe, output, temp_root, state, False, True, True)
            assert_unc_alias(server_exe, client_exe, output, temp_root, state, False, False)
            assert_unc_alias(server_exe, client_exe, output, temp_root, state, True, False)
        state["success"] = not state.get("issues")
    finally:
        cleanup_errors = []
        for process, log in reversed(ACTIVE_SERVERS[:]):
            try:
                stop_server(process, log)
            except Exception as error:
                cleanup_errors.append(str(error))
        if cleanup_errors:
            state["server_cleanup_errors"] = cleanup_errors
        report = output / ("guest-filesystem-isolated-native-unc-empty-directory-delete.json" if args.isolated_native_unc_empty_directory_delete_only
                           else "guest-filesystem-isolated-native-unc-truncate.json" if args.isolated_native_unc_truncate_only
                           else "guest-filesystem-isolated-native-unc.json" if (args.isolated_native_unc or args.isolated_native_unc_rw_only)
                           else "guest-filesystem-loopback.json")
        report.write_text(json.dumps(state, indent=2), encoding="utf-8")
        print(json.dumps(state, indent=2))
    if not state["success"]:
        raise AssertionError("Guest filesystem integration completed with product issues; see report")


if __name__ == "__main__":
    main()
