"""Mock the elevated-CI broker token worker without creating a process or touching real tokens."""
import ctypes
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import types

ROOT = pathlib.Path(__file__).resolve().parents[1]
PRODUCTION = ROOT / "Tests" / "WinFspPlan9Integration.py"


class FakeFunction:
    def __init__(self, implementation=lambda *args: 0):
        self.implementation = implementation
        self.argtypes = None
        self.restype = None

    def __call__(self, *args):
        return self.implementation(*args)


def pointer_value(value):
    return value.value if hasattr(value, "value") else int(value)


class MockWindowsApis:
    def __init__(self, mode, temp, executable):
        self.mode = mode
        self.temp = pathlib.Path(temp)
        self.executable = str(executable)
        self.tokens = {
            100: (1, 1, 0),  # elevated source primary
            101: (1, 0, 0),  # linked ordinary primary
            102: (2, 0, 0),  # identification-only linked impersonation token
            200: (1, 1, 0),  # LUA token before medium-IL correction
            201: (1, 1, 0),  # private duplicate with protected token/default DACL
            300: (1, 0, 0),  # ordinary child process token
        }
        self.linked_token = 101 if mode in ("linked", "timeout") else 102
        self.linked_available = mode != "fallback-no-linked"
        self.restricted_calls = []
        self.integrity_calls = []
        self.process_calls = []
        self.subprocess_calls = []
        self.terminated = []
        self.closed = []
        self.wait_results = [258, 0] if mode == "timeout" else [0]
        self.wait_calls = []
        self.api_errors = []
        self.child_check = False
        self.sid_text = None
        self.security_descriptors = {}
        self.object_acl_sddl = None
        self.default_acl_sddl = None
        self.duplicate_calls = []
        self.default_dacl_calls = []
        self.process_api = []
        self.integrity_levels = {100: 12288, 101: 8192, 102: 8192, 200: 12288,
                                 201: 12288, 300: 8192}
        self.sid_rid_storage = {}
        self.sid_count_storage = ctypes.c_ubyte(1)
        self.privilege_luids = {}
        self.workspace_path = None
        self.security_descriptors.update({
            900: "D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;AU)",
            901: "O:S-1-5-21-111-222-333-1001D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;S-1-5-21-111-222-333-1001)S:(ML;OICI;NW;;;ME)",
        })
        self.access_checks = []
        self.handle_inherit_calls = []
        self.attribute_handles = None
        self.attribute_list_deleted = False
        self.attribute_updates = []
        self.kernel = types.SimpleNamespace()
        self.advapi = types.SimpleNamespace()
        self._install_functions()

    def _fn(self, owner, name, implementation=lambda *args: 0):
        setattr(owner, name, FakeFunction(implementation))

    @staticmethod
    def _write_pointer(output, ctype, value):
        ctypes.cast(output, ctypes.POINTER(ctype))[0] = value

    def _install_functions(self):
        for name in ("GetLogicalDrives", "CreateEventW", "SetEvent", "WaitForSingleObject",
                     "CloseHandle", "CreateFileW", "CreateFileMappingW", "MapViewOfFile", "UnmapViewOfFile",
                     "GetCurrentProcess", "LocalFree", "GetExitCodeProcess", "TerminateProcess",
                     "CreateDirectoryW", "InitializeProcThreadAttributeList",
                     "UpdateProcThreadAttribute", "DeleteProcThreadAttributeList"):
            self._fn(self.kernel, name)
        self.kernel.GetCurrentProcess = FakeFunction(lambda: ctypes.c_void_p(5000))
        self.kernel.CloseHandle = FakeFunction(self._close_handle)
        self.kernel.LocalFree = FakeFunction(lambda _value: None)
        self.kernel.WaitForSingleObject = FakeFunction(self._wait)
        self.kernel.GetExitCodeProcess = FakeFunction(self._exit_code)
        self.kernel.TerminateProcess = FakeFunction(self._terminate)
        self.kernel.CreateDirectoryW = FakeFunction(self._create_directory)
        self.kernel.InitializeProcThreadAttributeList = FakeFunction(self._init_attribute_list)
        self.kernel.UpdateProcThreadAttribute = FakeFunction(self._update_attribute)
        self.kernel.DeleteProcThreadAttributeList = FakeFunction(self._delete_attribute)

        for name in ("OpenProcessToken", "GetTokenInformation", "CreateRestrictedToken",
                     "ConvertStringSidToSidW", "ConvertSidToStringSidW",
                     "ConvertStringSecurityDescriptorToSecurityDescriptorW", "DuplicateTokenEx",
                     "GetSecurityDescriptorDacl", "GetNamedSecurityInfoW",
                     "ConvertSecurityDescriptorToStringSecurityDescriptorW", "AccessCheck",
                     "GetLengthSid", "SetTokenInformation",
                     "CreateProcessWithTokenW", "CreateProcessAsUserW"):
            self._fn(self.advapi, name)
        self.advapi.OpenProcessToken = FakeFunction(self._open_process_token)
        self.advapi.GetTokenInformation = FakeFunction(self._get_token_information)
        self.advapi.CreateRestrictedToken = FakeFunction(self._create_restricted_token)
        self.advapi.ConvertStringSidToSidW = FakeFunction(self._convert_sid)
        self.advapi.ConvertSidToStringSidW = FakeFunction(self._sid_to_string)
        self.advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW = FakeFunction(self._convert_sddl)
        self.advapi.DuplicateTokenEx = FakeFunction(self._duplicate_token)
        self.advapi.GetSecurityDescriptorDacl = FakeFunction(self._get_dacl)
        self.advapi.GetNamedSecurityInfoW = FakeFunction(self._get_named_security_info)
        self.advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW = FakeFunction(self._sd_to_string)
        self.advapi.AccessCheck = FakeFunction(self._access_check)
        self.advapi.GetSidSubAuthorityCount = FakeFunction(lambda _sid: ctypes.pointer(self.sid_count_storage))
        self.advapi.GetSidSubAuthority = FakeFunction(self._sid_subauthority)
        self.advapi.LookupPrivilegeValueW = FakeFunction(self._lookup_privilege)
        self.advapi.GetLengthSid = FakeFunction(lambda _sid: 12)
        self.advapi.SetTokenInformation = FakeFunction(self._set_token_information)
        self.advapi.CreateProcessWithTokenW = FakeFunction(self._create_process)
        self.advapi.CreateProcessAsUserW = FakeFunction(self._create_process_as_user)

    def _close_handle(self, handle):
        self.closed.append(pointer_value(handle))
        return 1

    def _open_process_token(self, process, _access, output):
        process = pointer_value(process)
        token = 300 if process == 5000 and self.child_check else 100
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(token))
        return 1

    def _get_token_information(self, token, information_class, buffer, buffer_size, returned):
        token = pointer_value(token)
        if information_class == 11:  # TokenRestrictedSids, count first then data.
            self._write_pointer(returned, ctypes.c_uint32, 4)
            if not buffer:
                ctypes.set_last_error(122)  # ERROR_INSUFFICIENT_BUFFER
                return 0
            self._write_pointer(buffer, ctypes.c_uint32, self.tokens[token][2])
            return 1
        if information_class == 3:  # TokenPrivileges: no relevant privileges in the mock tokens.
            self._write_pointer(returned, ctypes.c_uint32, 4)
            if not buffer:
                ctypes.set_last_error(122)
                return 0
            self._write_pointer(buffer, ctypes.c_uint32, 0)
            return 1
        if information_class == 12:  # TokenSessionId
            self._write_pointer(returned, ctypes.c_uint32, 4)
            if not buffer:
                ctypes.set_last_error(122)
                return 0
            self._write_pointer(buffer, ctypes.c_uint32, 2)
            return 1
        if information_class == 25:  # TokenIntegrityLevel
            self._write_pointer(returned, ctypes.c_uint32, ctypes.sizeof(ctypes.c_void_p))
            if not buffer:
                ctypes.set_last_error(122)
                return 0
            sid_pointer = 1000 + token
            ctypes.cast(buffer, ctypes.POINTER(ctypes.c_void_p))[0] = ctypes.c_void_p(sid_pointer)
            self.sid_rid_storage[sid_pointer] = ctypes.c_uint32(self.integrity_levels[token])
            return 1
        if information_class == 19:  # TokenLinkedToken
            self._write_pointer(returned, ctypes.c_uint32, ctypes.sizeof(ctypes.c_void_p))
            if not self.linked_available:
                ctypes.set_last_error(1008)
                return 0
            self._write_pointer(buffer, ctypes.c_void_p, ctypes.c_void_p(self.linked_token))
            return 1
        if information_class == 1:  # TokenUser
            if not buffer:
                self._write_pointer(returned, ctypes.c_uint32, ctypes.sizeof(ctypes.c_void_p))
                ctypes.set_last_error(122)
                return 0
            token_user = ctypes.cast(buffer, ctypes.POINTER(ctypes.c_void_p))
            token_user[0] = ctypes.c_void_p(700)
            self._write_pointer(returned, ctypes.c_uint32, ctypes.sizeof(ctypes.c_void_p))
            return 1
        if information_class in (8, 20):  # TokenType / TokenIsElevated
            kind, elevated, _restricted = self.tokens[token]
            value = kind if information_class == 8 else elevated
            self._write_pointer(buffer, ctypes.c_uint32, value)
            self._write_pointer(returned, ctypes.c_uint32, 4)
            return 1
        raise AssertionError(f"Unexpected GetTokenInformation class: {information_class}")

    def _create_restricted_token(self, source, flags, disable_count, disable_sids,
                                 delete_count, delete_privileges, restricted_count,
                                 restricted_sids, output):
        self.restricted_calls.append((pointer_value(source), flags, disable_count, delete_count, restricted_count))
        if pointer_value(source) != 100 or flags != 4 or disable_count or delete_count or restricted_count:
            raise AssertionError("CreateRestrictedToken did not use the expected LUA-only isolated fixture")
        self.tokens[200] = (1, 1, 0)
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(200))
        return 1

    def _convert_sid(self, text, output):
        if text != "S-1-16-8192":
            raise AssertionError(f"Unexpected integrity SID: {text}")
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(600))
        return 1

    def _sid_to_string(self, sid, output):
        if pointer_value(sid) != 700:
            raise AssertionError("TokenUser SID was not used to protect the private token")
        self.sid_text = ctypes.create_unicode_buffer("S-1-5-21-111-222-333-1001")
        self._write_pointer(output, ctypes.c_wchar_p, ctypes.cast(self.sid_text, ctypes.c_wchar_p))
        return 1

    def _convert_sddl(self, sddl, revision, output, size):
        if revision != 1:
            raise AssertionError("Unexpected security descriptor revision")
        if "TOKEN_ALL_ACCESS" in sddl:
            raise AssertionError("Mock received symbolic rather than numeric access")
        if "0xF01FF" in sddl:
            expected = "D:P(A;;0xF01FF;;;SY)(A;;0xF01FF;;;S-1-5-21-111-222-333-1001)"
            if sddl != expected:
                raise AssertionError(f"Unexpected token object DACL: {sddl}")
            self.object_acl_sddl = sddl
            pointer = 800
        elif "GA" in sddl:
            expected = "D:P(A;;GA;;;SY)(A;;GA;;;S-1-5-21-111-222-333-1001)"
            if sddl != expected:
                raise AssertionError(f"Unexpected token default DACL: {sddl}")
            self.default_acl_sddl = sddl
            pointer = 801
        elif sddl.startswith("O:S-1-5-21-111-222-333-1001D:P"):
            expected = "O:S-1-5-21-111-222-333-1001D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;S-1-5-21-111-222-333-1001)S:(ML;OICI;NW;;;ME)"
            if sddl != expected:
                raise AssertionError(f"Unexpected owned workspace security descriptor: {sddl}")
            pointer = 804
        else:
            raise AssertionError(f"Unexpected private-token SDDL: {sddl}")
        self.security_descriptors[pointer] = sddl
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(pointer))
        if size:
            self._write_pointer(size, ctypes.c_uint32, 20)
        return 1

    def _duplicate_token(self, token, access, attributes, level, token_type, output):
        source = pointer_value(token)
        self.duplicate_calls.append((source, access, level, token_type))
        if source in (101, 201) and access == 8 and attributes is None and level == 1 and token_type == 2:
            self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(401))
            return 1
        if source != 200 or access != 0xF01FF or level != 2 or token_type != 1:
            raise AssertionError("Private LUA token was not duplicated as an all-access primary")
        class Attributes(ctypes.Structure):
            _fields_ = [("length", ctypes.c_uint32), ("descriptor", ctypes.c_void_p),
                        ("inherit", ctypes.c_int)]
        attrs = ctypes.cast(attributes, ctypes.POINTER(Attributes)).contents
        if attrs.length != ctypes.sizeof(Attributes) or pointer_value(attrs.descriptor) != 800 or attrs.inherit:
            raise AssertionError("DuplicateTokenEx did not receive the protected token object DACL")
        self.tokens[201] = self.tokens[source]
        self.integrity_levels[201] = self.integrity_levels[source]
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(201))
        return 1

    def _get_dacl(self, descriptor, present, acl, defaulted):
        pointer = pointer_value(descriptor)
        if pointer not in self.security_descriptors:
            raise AssertionError("DACL queried from an unknown security descriptor")
        self._write_pointer(present, ctypes.c_int, 1)
        self._write_pointer(acl, ctypes.c_void_p, 802 if pointer == 801 else 803)
        self._write_pointer(defaulted, ctypes.c_int, 0)
        return 1

    def _get_named_security_info(self, path, object_type, security_info, owner, group, dacl, sacl, output):
        value = str(path)
        if value == str(self.temp.resolve()):
            descriptor = 900
        elif self.workspace_path is not None and value == str(self.workspace_path):
            descriptor = 901
        else:
            raise AssertionError(f"Unexpected workspace ACL inspection path: {value}")
        self._write_pointer(output, ctypes.c_void_p, ctypes.c_void_p(descriptor))
        return 0

    def _sd_to_string(self, descriptor, revision, security_information, output, size):
        pointer = pointer_value(descriptor)
        if revision != 1 or pointer not in self.security_descriptors:
            raise AssertionError("Unexpected security descriptor string conversion")
        self.sd_text = ctypes.create_unicode_buffer(self.security_descriptors[pointer])
        self._write_pointer(output, ctypes.c_wchar_p, ctypes.cast(self.sd_text, ctypes.c_wchar_p))
        return 1

    def _access_check(self, descriptor, token, desired, mapping, privileges, size, granted, allowed):
        pointer = pointer_value(descriptor)
        if pointer not in (900, 901) or pointer_value(token) != 401 or desired != 2:
            raise AssertionError("Workspace DACL check used an unexpected descriptor/token/access mask")
        self.access_checks.append((pointer, pointer_value(token), desired))
        self._write_pointer(granted, ctypes.c_uint32, desired)
        self._write_pointer(allowed, ctypes.c_int, 1)
        return 1

    def _create_directory(self, path, attributes):
        class SecurityAttributes(ctypes.Structure):
            _fields_ = [("length", ctypes.c_uint32), ("descriptor", ctypes.c_void_p),
                        ("inherit", ctypes.c_int)]
        attrs = ctypes.cast(attributes, ctypes.POINTER(SecurityAttributes)).contents
        if attrs.length != ctypes.sizeof(SecurityAttributes) or pointer_value(attrs.descriptor) != 804 or attrs.inherit:
            raise AssertionError("Owned workspace was not created atomically with its protected ACL")
        self.workspace_path = pathlib.Path(str(path))
        self.workspace_path.mkdir()
        return 1

    def _init_attribute_list(self, attribute_list, count, flags, size):
        if count != 1 or flags != 0:
            raise AssertionError("Unexpected process attribute list shape")
        if not attribute_list:
            ctypes.cast(size, ctypes.POINTER(ctypes.c_size_t))[0] = 128
            ctypes.set_last_error(122)
            return 0
        ctypes.cast(size, ctypes.POINTER(ctypes.c_size_t))[0] = 128
        self.attribute_list_address = ctypes.cast(attribute_list, ctypes.c_void_p).value
        return 1

    def _update_attribute(self, attribute_list, flags, attribute, value, size, previous, returned):
        if flags != 0 or attribute != 0x20002 or size != 2 * ctypes.sizeof(ctypes.c_void_p):
            raise AssertionError("Worker HANDLE_LIST attribute was not constrained to two handles")
        handles = ctypes.cast(value, ctypes.POINTER(ctypes.c_void_p))
        self.attribute_handles = (pointer_value(handles[0]), pointer_value(handles[1]))
        if self.attribute_handles != (7001, 7002):
            raise AssertionError(f"Unexpected inherited worker handles: {self.attribute_handles}")
        self.attribute_updates.append(attribute)
        return 1

    def _delete_attribute(self, _attribute_list):
        self.attribute_list_deleted = True

    def _set_handle_inheritable(self, handle, inheritable):
        self.handle_inherit_calls.append((handle, inheritable))

    def _set_token_information(self, token, information_class, label, size):
        selected = pointer_value(token)
        if selected != 201:
            raise AssertionError("Only the protected private LUA duplicate may be modified")
        if information_class == 6:  # TokenDefaultDacl
            acl = ctypes.cast(label, ctypes.POINTER(ctypes.c_void_p))[0]
            if pointer_value(acl) != 802 or size != ctypes.sizeof(ctypes.c_void_p):
                raise AssertionError("Private token default DACL was not installed from the self/SYSTEM ACL")
            self.default_dacl_calls.append((selected, pointer_value(acl), size))
            return 1
        if information_class != 25:
            raise AssertionError(f"Unexpected SetTokenInformation class: {information_class}")
        attr_offset = ctypes.sizeof(ctypes.c_void_p)
        attributes = ctypes.c_uint32.from_address(ctypes.cast(label, ctypes.c_void_p).value + attr_offset).value
        self.integrity_calls.append((selected, information_class, attributes, size))
        if attributes != 0x20:
            raise AssertionError(f"Unexpected integrity group attributes: {attributes:#x}")
        self.tokens[201] = (1, 0, 0)
        self.integrity_levels[201] = 8192
        return 1

    def _sid_subauthority(self, sid, _index):
        pointer = pointer_value(sid)
        if pointer not in self.sid_rid_storage:
            raise AssertionError(f"Unexpected integrity SID pointer: {pointer}")
        return ctypes.pointer(self.sid_rid_storage[pointer])

    def _lookup_privilege(self, _system, name, output):
        value = self.privilege_luids.setdefault(name, len(self.privilege_luids) + 1)
        class Luid(ctypes.Structure):
            _fields_ = [("low", ctypes.c_uint32), ("high", ctypes.c_int32)]
        ctypes.cast(output, ctypes.POINTER(Luid))[0] = Luid(value, 0)
        return 1

    def _create_process(self, token, logon_flags, application, command, creation_flags,
                        environment, cwd, startup, process_info):
        selected = pointer_value(token)
        self.process_api.append("CreateProcessWithTokenW")
        self.process_calls.append((selected, logon_flags, application, command.value,
                                   creation_flags, cwd))
        if selected != 101 or logon_flags != 0 or creation_flags != 0x08000000:
            raise AssertionError("Worker process did not use the selected ordinary primary token and fixed flags")
        self._run_mock_child()
        self._write_process_info(process_info)
        return 1

    def _create_process_as_user(self, token, application, command, process_attributes,
                                thread_attributes, inherit_handles, creation_flags,
                                environment, cwd, startup, process_info):
        if pointer_value(token) != 201 or application != sys.executable or not inherit_handles or creation_flags != 0x08080000:
            raise AssertionError("Private LUA worker did not use CreateProcessAsUserW with fixed flags")
        class StartupInfo(ctypes.Structure):
            _fields_ = [("cb", ctypes.c_uint32), ("reserved", ctypes.c_wchar_p),
                        ("desktop", ctypes.c_wchar_p), ("title", ctypes.c_wchar_p),
                        ("x", ctypes.c_uint32), ("y", ctypes.c_uint32),
                        ("xsize", ctypes.c_uint32), ("ysize", ctypes.c_uint32),
                        ("xchars", ctypes.c_uint32), ("ychars", ctypes.c_uint32),
                        ("fill", ctypes.c_uint32), ("flags", ctypes.c_uint32),
                        ("show", ctypes.c_uint16), ("reserved_size", ctypes.c_uint16),
                        ("reserved_data", ctypes.POINTER(ctypes.c_ubyte)),
                        ("stdin", ctypes.c_void_p), ("stdout", ctypes.c_void_p),
                        ("stderr", ctypes.c_void_p)]
        start = ctypes.cast(startup, ctypes.POINTER(StartupInfo)).contents
        handles = (pointer_value(start.stdin), pointer_value(start.stdout), pointer_value(start.stderr))
        if start.cb <= ctypes.sizeof(StartupInfo) or start.flags != 0x100 or handles != (7002, 7001, 7001):
            raise AssertionError("STARTUPINFOEX standard handles were not the owned NUL/log handles")
        attrs = ctypes.c_void_p.from_address(ctypes.cast(startup, ctypes.c_void_p).value + ctypes.sizeof(StartupInfo)).value
        if attrs != self.attribute_list_address or self.attribute_handles != (7001, 7002) or self.attribute_updates != [0x20002]:
            raise AssertionError("STARTUPINFOEX did not contain the exact HANDLE_LIST whitelist")
        self.process_api.append("CreateProcessAsUserW")
        self.process_calls.append((pointer_value(token), None, application, command.value,
                                   creation_flags, cwd))
        self._run_mock_child()
        self._write_process_info(process_info)
        return 1

    def _run_mock_child(self):
        if self.mode != "timeout":
            self.child_check = True
            self.module.check_broker_ordinary_token(self.executable)
            self.child_check = False
            (self.workspace_path / "ordinary-token-result.txt").write_text("passed\n", encoding="utf-8")
            worker_log = self.workspace_path / "worker-output.log"
            if not worker_log.exists():
                worker_log.write_text("mock child diagnostics\n", encoding="utf-8")

    @staticmethod
    def _write_process_info(process_info):
        class ProcessInfo(ctypes.Structure):
            _fields_ = [("process", ctypes.c_void_p), ("thread", ctypes.c_void_p),
                        ("pid", ctypes.c_uint32), ("tid", ctypes.c_uint32)]
        info = ctypes.cast(process_info, ctypes.POINTER(ProcessInfo)).contents
        info.process, info.thread, info.pid, info.tid = 301, 302, 9001, 9002

    def _wait(self, handle, timeout_ms):
        self.wait_calls.append((pointer_value(handle), timeout_ms))
        if not self.wait_results:
            raise AssertionError("Unexpected extra worker wait")
        return self.wait_results.pop(0)

    def _exit_code(self, handle, output):
        if pointer_value(handle) != 301:
            raise AssertionError("Exit code queried for a process other than the created worker")
        self._write_pointer(output, ctypes.c_uint32, 0)
        return 1

    def _terminate(self, handle, code):
        self.terminated.append((pointer_value(handle), code))
        return 1


def load_production_module(apis):
    module = types.ModuleType("winfsp_plan9_integration_mocked")
    module.__file__ = str(PRODUCTION)
    exec(compile(PRODUCTION.read_text(encoding="utf-8"), str(PRODUCTION), "exec"), module.__dict__)
    apis.module = module
    return module


def run_scenario(mode, timeout=False):
    with tempfile.TemporaryDirectory(prefix="WinFspTokenMock-") as temp:
        executable = pathlib.Path(temp) / "NanaBox.exe"
        executable.write_bytes(b"mock placeholder; not executed")
        apis = MockWindowsApis(mode, temp, executable)
        real_windll = ctypes.WinDLL
        ctypes.WinDLL = lambda name, **_kwargs: apis.advapi if name.lower() == "advapi32" else apis.kernel
        module = load_production_module(apis)
        original_module_os = module.os
        module.os = types.SimpleNamespace(devnull=os.devnull,
                                          set_handle_inheritable=apis._set_handle_inheritable)
        old_msvcrt = sys.modules.get("msvcrt")
        fake_msvcrt = types.ModuleType("msvcrt")
        os_handle_values = iter((7001, 7002))
        fake_msvcrt.get_osfhandle = lambda _fd: next(os_handle_values)
        sys.modules["msvcrt"] = fake_msvcrt
        real_subprocess_run = subprocess.run
        calls = []

        def mocked_run(command, **kwargs):
            calls.append((command, kwargs))
            return types.SimpleNamespace(returncode=5, stdout="", stderr="")

        module.subprocess.run = mocked_run
        try:
            if timeout:
                apis.wait_results = [258, 0]
                try:
                    module.run_broker_ordinary_rejection(str(executable), temp)
                except RuntimeError as error:
                    if "did not finish" not in str(error):
                        raise
                else:
                    raise AssertionError("Timed out ordinary-token child was treated as successful")
                assert apis.terminated == [(301, 1)], apis.terminated
                assert all(handle not in (100, 101, 102, 200, 300, 5000) for handle, _code in apis.terminated)
                assert not calls, "timeout worker should not run the child rejection probe"
                assert (301, 30000) in apis.wait_calls and (301, 5000) in apis.wait_calls
                assert 301 in apis.closed and 302 in apis.closed
                print("PASS timeout kills only the created child process handle")
                return

            module.run_broker_ordinary_rejection(str(executable), temp)
            temp_path = apis.workspace_path / "ordinary-token-result.txt"
            assert temp_path.exists(), (temp, list(pathlib.Path(temp).iterdir()), apis.process_calls)
            assert temp_path.read_text(encoding="utf-8") == "passed\n"
            assert len(apis.process_calls) == 1, apis.process_calls
            command, kwargs = calls[0]
            expected = [str(executable), "--guest", "f731ac48-403a-4c16-9c20-85cb29dbd3a7",
                        "27458", "root", "*", "--volume-prefix", "BrokerDenied",
                        "--broker-endpoint", "NanaBox.GuestFilesystem.DeniedProbe"]
            assert command == expected, command
            assert kwargs == {"capture_output": True, "text": True, "timeout": 15}, kwargs
            assert apis.tokens[100] == (1, 1, 0), "source process token changed"
            assert apis.tokens[300] == (1, 0, 0), "child ordinary token did not satisfy the real-token gate"
            assert apis.terminated == [], apis.terminated
            assert 301 in apis.closed and 302 in apis.closed
            assert apis.workspace_path.is_dir() and apis.workspace_path.parent == pathlib.Path(temp).resolve()
            assert apis.access_checks == [(900, 401, 2), (901, 401, 2)], apis.access_checks

            if mode == "linked":
                assert apis.process_calls[0][0] == 101
                assert apis.process_api == ["CreateProcessWithTokenW"]
                assert not apis.restricted_calls and not apis.integrity_calls
                assert apis.duplicate_calls == [(101, 8, 1, 2)]
                assert not apis.default_dacl_calls
                print("PASS verified linked ordinary primary selected before fallback")
            else:
                assert apis.process_calls[0][0] == 201
                assert apis.process_api == ["CreateProcessAsUserW"]
                assert apis.restricted_calls == [(100, 4, 0, 0, 0)], apis.restricted_calls
                assert apis.duplicate_calls == [(200, 0xF01FF, 2, 1), (201, 8, 1, 2)], apis.duplicate_calls
                assert apis.object_acl_sddl == "D:P(A;;0xF01FF;;;SY)(A;;0xF01FF;;;S-1-5-21-111-222-333-1001)"
                assert apis.default_acl_sddl == "D:P(A;;GA;;;SY)(A;;GA;;;S-1-5-21-111-222-333-1001)"
                assert apis.default_dacl_calls == [(201, 802, ctypes.sizeof(ctypes.c_void_p))]
                assert apis.integrity_calls and apis.integrity_calls[0][2] == 0x20
                assert apis.tokens[200] == (1, 1, 0) and apis.tokens[100] == (1, 1, 0)
                assert apis.integrity_levels[201] == 8192
                assert apis.attribute_list_deleted
                assert (apis.workspace_path / "worker-output.log").exists()
                assert apis.handle_inherit_calls == [(7001, True), (7002, True), (7002, False), (7001, False)], apis.handle_inherit_calls
                print("PASS identification linked token falls back to LUA and medium integrity")
            print("PASS fixed broker denial request returned exit 5 in mocked child")
        finally:
            module.subprocess.run = real_subprocess_run
            module.os = original_module_os
            if old_msvcrt is None:
                sys.modules.pop("msvcrt", None)
            else:
                sys.modules["msvcrt"] = old_msvcrt
            ctypes.WinDLL = real_windll


def main():
    source = PRODUCTION.read_text(encoding="utf-8")
    compile(source, str(PRODUCTION), "exec")
    print("PASS Python syntax compile")
    run_scenario("linked")
    run_scenario("identification")
    run_scenario("timeout", timeout=True)
    module = types.ModuleType("winfsp_worker_output_mock")
    exec(compile(source, str(PRODUCTION), "exec"), module.__dict__)
    with tempfile.TemporaryDirectory(prefix="WinFspBoundedWorkerLog-") as temp:
        log = pathlib.Path(temp) / "worker-output.log"
        log.write_bytes(b"x" * 5000 + b"y" * 65536)
        output = module.broker_worker_output(log)
        prefix = "worker stdout/stderr (70536 bytes; last 65536):\n"
        assert output.startswith(prefix) and output[len(prefix):] == "y" * 65536
        print("PASS child stdout/stderr diagnostics are bounded to the last 65536 bytes")
    print("All WinFsp broker token worker mock checks passed; no real worker, broker, or mount was created.")


if __name__ == "__main__":
    main()
