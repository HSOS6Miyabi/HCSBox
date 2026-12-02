"""Integration test: mount a disposable in-memory 9P2000.L server through WinFsp."""
import ctypes
import mmap
import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import traceback
import time
import uuid

P = lambda fmt, *values: struct.pack("<" + fmt, *values)
S = lambda text: P("H", len(text.encode("utf-8"))) + text.encode("utf-8")

class Message:
    def __init__(self, data):
        self.data = data
        self.pos = 0
    def get(self, fmt):
        size = struct.calcsize("<" + fmt)
        result = struct.unpack_from("<" + fmt, self.data, self.pos)
        self.pos += size
        return result[0] if len(result) == 1 else result
    def raw(self, count):
        result = self.data[self.pos:self.pos+count]
        assert len(result) == count
        self.pos += count
        return result
    def string(self):
        return self.raw(self.get("H")).decode("utf-8")
    def end(self):
        assert self.pos == len(self.data), (self.pos, len(self.data))

class Node:
    counter = 0
    def __init__(self, directory=False, contents=b""):
        Node.counter += 1
        self.id = Node.counter
        self.directory = directory
        self.children = {}
        self.data = bytearray(contents)
        self.mode = (0o040000 if directory else 0o100000) | 0o777
    def qid(self):
        return P("BIQ", 128 if self.directory else 0, 0, self.id)

class Server:
    def __init__(self, pause_after_version=False):
        self.root = Node(True)
        self.root.children["hello.txt"] = Node(contents=b"Hello 9P")
        self.root.children["comma,semicolon;.txt"] = Node(contents=b"valid punctuation")
        self.root.children["Unicode-\u4e16\u754c.txt"] = Node(contents=b"UTF-8")
        self.fids = {}
        self.error = None
        self.calls = []
        self.pause_after_version = pause_after_version
        self.version_seen = threading.Event()
        self.release_version = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.port = self.listener.getsockname()[1]
        self.listener.settimeout(30)
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()
    def node(self, fid):
        if fid not in self.fids:
            raise OSError(9, "Unknown fid")
        return self.fids[fid]
    def call(self, typ, r):
        self.calls.append(typ)
        if typ == 100:
            assert r.get("I") >= 4096 and r.string() == "9P2000.L"
            return P("I", 8192) + S("9P2000.L")
        if typ == 104:
            fid, afid = r.get("II")
            assert afid == 0xffffffff and r.string() == "" and r.string() == "TestShare"
            assert r.get("I") == 0xffffffff
            self.fids[fid] = self.root
            return self.root.qid()
        if typ == 110:
            fid, new, count = r.get("IIH")
            node = self.node(fid)
            names = [r.string() for _ in range(count)]
            result = []
            for name in names:
                if not node.directory or name not in node.children:
                    if not result:
                        raise OSError(2, "Missing path")
                    break
                node = node.children[name]
                result.append(node.qid())
            self.fids[new] = node
            return P("H", len(result)) + b"".join(result)
        if typ == 24:
            node = self.node(r.get("I")); r.get("Q")
            size = 0 if node.directory else len(node.data)
            return P("Q", 0x3fff) + node.qid() + P("III", node.mode, 0, 0) + P("QQQQQ", 1, 0, size, 4096, (size+511)//512) + P("QQQQQQQQQQ", 1700000000,0,1700000000,0,1700000000,0,1700000000,0,0,0)
        if typ == 8:
            self.node(r.get("I"))
            return P("IIQQQQQQI", 0,4096,100000,80000,80000,10000,9900,1,255)
        if typ == 12:
            node=self.node(r.get("I"));flags=r.get("I")
            if flags & 0x200:node.data.clear()
            return node.qid()+P("I",4096)
        if typ == 14:
            fid=r.get("I");name=r.string();flags,mode,gid=r.get("III")
            parent=self.node(fid)
            if name in parent.children:raise OSError(17,"Exists")
            node=Node();node.mode=0o100000|mode
            parent.children[name]=node;self.fids[fid]=node
            return node.qid()+P("I",4096)
        if typ in (116,118):
            fid,offset,count=r.get("IQI");node=self.node(fid)
            if typ==116:
                data=node.data[offset:offset+count]
                return P("I",len(data))+data
            data=r.raw(count);end=offset+count
            if end>len(node.data):node.data.extend(b"\0"*(end-len(node.data)))
            node.data[offset:end]=data
            return P("I",count)
        if typ==40:
            fid,offset,count=r.get("IQI");node=self.node(fid)
            names=list(node.children.items())
            result=bytearray()
            for index,(name,child) in enumerate(names[offset:],offset+1):
                entry=child.qid()+P("QB",index,4 if child.directory else 8)+S(name)
                if len(result)+len(entry)>count:break
                result+=entry
            return P("I",len(result))+result
        if typ==26:
            node=self.node(r.get("I"));valid,mode,uid,gid=r.get("IIII")
            size,at,an,mt,mn=r.get("QQQQQ")
            if valid&1:node.mode=(node.mode&0o170000)|(mode&0o777)
            if valid&8:
                if size>len(node.data):node.data.extend(b"\0"*(size-len(node.data)))
                else:del node.data[size:]
            return b""
        if typ==50:
            self.node(r.get("I"));r.get("I");return b""
        if typ==72:
            parent=self.node(r.get("I"));name=r.string();mode,gid=r.get("II")
            if name in parent.children:raise OSError(17,"Exists")
            child=Node(True);child.mode=0o040000|mode;parent.children[name]=child
            return child.qid()
        if typ==74:
            parent=self.node(r.get("I"));old=r.string();dest=self.node(r.get("I"));new=r.string()
            if old not in parent.children:raise OSError(2,"Missing")
            dest.children[new]=parent.children.pop(old);return b""
        if typ==76:
            parent=self.node(r.get("I"));name=r.string();flags=r.get("I")
            if flags not in (0,0x200):raise OSError(22,"Invalid unlink flags")
            if not parent.directory:raise OSError(20,"Not a directory")
            if name not in parent.children:raise OSError(2,"Missing")
            child=parent.children[name]
            if child.directory!=(flags==0x200):raise OSError(21 if child.directory else 20,"Wrong file type")
            if child.directory and child.children:raise OSError(39,"Not empty")
            del parent.children[name]
            return b""
        if typ==122:
            fid=r.get("I");node=self.node(fid);del self.fids[fid]
            def remove(parent):
                for name,child in list(parent.children.items()):
                    if child is node:
                        if child.directory and child.children:raise OSError(39,"Not empty")
                        del parent.children[name];return True
                    if child.directory and remove(child):return True
                return False
            if not remove(self.root):raise OSError(2,"Missing")
            return b""
        raise AssertionError("Unexpected 9P operation "+str(typ))
    @staticmethod
    def receive(connection,count):
        result=bytearray()
        while len(result)<count:
            part=connection.recv(count-len(result))
            if not part:
                if not result:return None
                raise RuntimeError("Truncated request")
            result+=part
        return bytes(result)
    def serve(self):
        try:
            with self.listener.accept()[0] as connection:
                connection.settimeout(30)
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                while True:
                    header=self.receive(connection,4)
                    if header is None:break
                    size=struct.unpack("<I",header)[0]
                    assert 7<=size<=1024*1024
                    r=Message(self.receive(connection,size-4))
                    typ,tag=r.get("BH")
                    if typ==100 and self.pause_after_version:
                        self.version_seen.set()
                        if not self.release_version.wait(20):
                            raise TimeoutError("Timed out waiting to release the gated 9P version reply")
                    try:
                        if typ==120:
                            fid=r.get("I");self.node(fid);del self.fids[fid];body=b""
                        else:body=self.call(typ,r)
                        r.end();reply=typ+1
                    except OSError as error:
                        body=P("I",error.errno);reply=7
                    # Split the header and body to exercise partial socket reads.
                    connection.sendall(P("I",7+len(body)))
                    connection.sendall(P("BH",reply,tag)+body)
        except Exception as error:
            self.error=error
            traceback.print_exc()
            print('9P server last requests:', self.calls[-40:], file=sys.stderr, flush=True)
        finally:self.listener.close()

class SlowDripServer:
    """Return a valid Tversion frame slowly enough to test the production exchange deadline."""
    def __init__(self, interval=1.0):
        self.interval=interval
        self.request_seen=threading.Event()
        self.sent=0
        self.error=None
        self.listener=socket.socket()
        self.listener.bind(("127.0.0.1",0))
        self.listener.listen(1)
        self.port=self.listener.getsockname()[1]
        self.listener.settimeout(20)
        self.thread=threading.Thread(target=self.serve,daemon=True)
        self.thread.start()
    def serve(self):
        try:
            with self.listener.accept()[0] as connection:
                connection.settimeout(20)
                header=Server.receive(connection,4)
                if header is None:raise RuntimeError("Client disconnected before Tversion")
                size=struct.unpack("<I",header)[0]
                request=Server.receive(connection,size-4)
                if request is None or len(request)<3:
                    raise RuntimeError("Client sent a truncated Tversion request")
                typ,tag=struct.unpack_from("<BH",request)
                if typ!=100:raise AssertionError(f"Expected Tversion, got message {typ}")
                body=P("I",8192)+S("9P2000.L")
                connection.sendall(P("I",7+len(body)))
                self.request_seen.set()
                for byte in bytes((101,))+P("H",tag)+body:
                    connection.sendall(bytes((byte,)))
                    self.sent+=1
                    time.sleep(self.interval)
        except (BrokenPipeError,ConnectionResetError,OSError) as error:
            # Closing the stream on the client's deadline is the expected outcome.
            if not self.request_seen.is_set():self.error=error
        except Exception as error:
            self.error=error
            traceback.print_exc()
        finally:self.listener.close()

kernel=ctypes.WinDLL("kernel32",use_last_error=True)
kernel.GetLogicalDrives.restype=ctypes.c_uint32
kernel.CreateEventW.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_int,ctypes.c_wchar_p]
kernel.CreateEventW.restype=ctypes.c_void_p
kernel.SetEvent.argtypes=[ctypes.c_void_p]
kernel.WaitForSingleObject.argtypes=[ctypes.c_void_p,ctypes.c_uint32]
kernel.WaitForSingleObject.restype=ctypes.c_uint32
kernel.CloseHandle.argtypes=[ctypes.c_void_p]
kernel.CreateFileW.argtypes=[ctypes.c_wchar_p,ctypes.c_uint32,ctypes.c_uint32,
    ctypes.c_void_p,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_void_p]
kernel.CreateFileW.restype=ctypes.c_void_p
kernel.CreateFileMappingW.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_uint32,
    ctypes.c_uint32,ctypes.c_uint32,ctypes.c_wchar_p]
kernel.CreateFileMappingW.restype=ctypes.c_void_p
kernel.MapViewOfFile.argtypes=[ctypes.c_void_p,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_uint32,ctypes.c_size_t]
kernel.MapViewOfFile.restype=ctypes.c_void_p
kernel.UnmapViewOfFile.argtypes=[ctypes.c_void_p]

def check_image_section(path):
    # Map the test client's own PE image through the filesystem; do not execute it.
    handle=kernel.CreateFileW(str(path),0x80000000,7,None,3,0,None)
    if handle==ctypes.c_void_p(-1).value:raise ctypes.WinError(ctypes.get_last_error())
    try:
        mapping=kernel.CreateFileMappingW(handle,None,0x01000002,0,0,None) # SEC_IMAGE | PAGE_READONLY
        if not mapping:raise ctypes.WinError(ctypes.get_last_error())
        try:
            view=kernel.MapViewOfFile(mapping,4,0,0,0) # FILE_MAP_READ
            if not view:raise ctypes.WinError(ctypes.get_last_error())
            try:assert ctypes.string_at(view,2)==b"MZ"
            finally:kernel.UnmapViewOfFile(view)
        finally:kernel.CloseHandle(mapping)
    finally:kernel.CloseHandle(handle)

def run(exe, readonly, mappings=False, volume_alias=None):
    server=Server()
    if mappings:
        server.root.children["image.exe"]=Node(contents=pathlib.Path(exe).read_bytes())
    event_name="Local\\NanaBox.Plan9.Test."+uuid.uuid4().hex
    event=kernel.CreateEventW(None,0,0,event_name)
    busy=kernel.CreateEventW(None,0,0,event_name+".Busy")
    assert event and busy
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-") as temp:
        if volume_alias is None:
            mount=pathlib.Path(temp)/"mount"
            mount_arg=str(mount)
        else:
            # Network-mode WinFsp filesystems use a UNC prefix and require a
            # drive-letter or automatic mount point, not a directory mount.
            used=kernel.GetLogicalDrives()
            letters=[chr(code) for code in range(ord("Z"),ord("C"),-1) if not used&(1<<(code-ord("A")))]
            if not letters:raise RuntimeError("No free drive letter for the per-share UNC test")
            mount=pathlib.Path(letters[0]+":\\")
            mount_arg=letters[0]+":"
        log=pathlib.Path(temp)/"client.log"
        command=[exe,"--test-loopback",str(server.port),"TestShare",mount_arg,"--stop-event",event_name,"--busy-event",event_name+".Busy"]
        if readonly:command.append("--read-only")
        if volume_alias is not None:command.extend(["--volume-prefix",volume_alias])
        with log.open("wb") as output:
            process=subprocess.Popen(command,stdout=output,stderr=subprocess.STDOUT)
            try:
                deadline=time.monotonic()+25
                while not (mount/"hello.txt").exists():
                    if process.poll() is not None or time.monotonic()>deadline:
                        raise RuntimeError("9P mount did not become ready")
                    time.sleep(.1)
                assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                assert (mount/"Unicode-\u4e16\u754c.txt").read_bytes()==b"UTF-8"
                assert "hello.txt" in os.listdir(mount)
                assert (mount/"comma,semicolon;.txt").read_bytes()==b"valid punctuation"
                if volume_alias is not None:
                    # Validate the advertised per-share alias directly. Root
                    # enumeration on the reserved host UNC is not part of the contract.
                    share_unc=pathlib.Path("\\\\vm$\\"+volume_alias)
                    assert (share_unc/"hello.txt").read_bytes()==(mount/"hello.txt").read_bytes()
                    assert (share_unc/"Unicode-\u4e16\u754c.txt").read_bytes()==(mount/"Unicode-\u4e16\u754c.txt").read_bytes()
                    assert set(os.listdir(share_unc))==set(os.listdir(mount))
                    try:
                        (share_unc/"hello.txt").write_bytes(b"must remain read-only")
                    except OSError:
                        pass
                    else:
                        raise AssertionError("Read-only volume alias accepted a write")
                    assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                if mappings:
                    # Windows page faults and mmap APIs may hold the Python GIL.
                    # Keep the 9P server independent of the mapping process.
                    subprocess.run([sys.executable,__file__,"--check-read-maps",str(mount)],
                                   check=True,timeout=60)
                if readonly:
                    try:
                        (mount/"hello.txt").write_bytes(b"changed")
                    except OSError:pass
                    else:raise AssertionError("Read-only mount accepted write")
                    assert (mount/"hello.txt").read_bytes()==b"Hello 9P"
                else:
                    data=bytes(range(251))*1000
                    child=mount/"folder";child.mkdir()
                    file=child/"data.bin"
                    with file.open("w+b") as stream:
                        stream.write(data);stream.flush();os.fsync(stream.fileno())
                        stream.seek(17003);assert stream.read(119)==data[17003:17122]
                        stream.seek(80003);stream.write(b"XYZ");stream.flush()
                        stream.truncate(120003)
                    expected=data[:80003]+b"XYZ"+data[80006:120003]
                    assert file.read_bytes()==expected
                    if mappings:
                        subprocess.run([sys.executable,__file__,"--check-write-map",str(file)],
                                       check=True,timeout=60)
                        expected=expected[:30001]+b"MAP"+expected[30004:]
                        assert file.read_bytes()==expected
                    renamed=mount/"renamed.bin";file.rename(renamed)
                    assert renamed.read_bytes()==expected
                    renamed.unlink();child.rmdir()
                    assert not renamed.exists() and not child.exists()
                with (mount/"hello.txt").open("rb") as held:
                    assert kernel.SetEvent(event)
                    assert kernel.WaitForSingleObject(busy,5000)==0, "Busy mount was not protected"
                    assert process.poll() is None and held.read()==b"Hello 9P"
                assert kernel.SetEvent(event)
                cached_section=False
                if mappings:
                    # A Windows image control area can retain the file object after
                    # every user mapping and handle has closed. Preserve the normal
                    # busy response; terminate only this disposable test fixture.
                    result=kernel.WaitForSingleObject(busy,2000)
                    assert result in (0,258)
                    if result==0:
                        assert process.poll() is None
                        cached_section=True
                        process.kill()
                        process.wait(timeout=20)
                if not cached_section:
                    assert process.wait(timeout=20)==0
                server.thread.join(10)
                assert not server.thread.is_alive()
                if cached_section:
                    assert server.error is None or isinstance(server.error,ConnectionResetError),server.error
                else:
                    assert server.error is None,server.error
                    assert not server.fids,server.fids
                deadline=time.monotonic()+10
                while mount.exists() and time.monotonic()<deadline:time.sleep(.1)
                assert not mount.exists()
                if mappings:
                    print("Mapped data and PE image tests passed; cached section retained:",cached_section)
                if readonly:assert not any(t in server.calls for t in (14,118,122,26,72,74))
                else:assert all(t in server.calls for t in (14,118,116,76,26,72,74,50))
            except Exception:
                print('Server error:', repr(server.error), 'last requests:', server.calls[-40:], flush=True)
                raise
            finally:
                kernel.SetEvent(event)
                if process.poll() is None:
                    try:process.wait(timeout=10)
                    except subprocess.TimeoutExpired:process.kill();process.wait()
                kernel.CloseHandle(event)
                kernel.CloseHandle(busy)
                output.flush()
                print(log.read_text(encoding="utf-8",errors="replace"))
    print("WinFsp 9P mount passed:", "read-only" if readonly else "read-write")

def broker_token_api():
    from ctypes import wintypes as w
    advapi=ctypes.WinDLL("advapi32",use_last_error=True)
    kernel.GetCurrentProcess.restype=w.HANDLE
    advapi.OpenProcessToken.argtypes=[w.HANDLE,w.DWORD,ctypes.POINTER(w.HANDLE)]
    advapi.OpenProcessToken.restype=w.BOOL
    advapi.GetTokenInformation.argtypes=[w.HANDLE,ctypes.c_int,ctypes.c_void_p,w.DWORD,ctypes.POINTER(w.DWORD)]
    advapi.GetTokenInformation.restype=w.BOOL
    return advapi

def broker_token_state(advapi,token):
    def scalar(kind):
        value=ctypes.c_uint32();size=ctypes.c_uint32()
        if not advapi.GetTokenInformation(token,kind,ctypes.byref(value),ctypes.sizeof(value),ctypes.byref(size)):
            raise ctypes.WinError(ctypes.get_last_error())
        return value.value
    size=ctypes.c_uint32()
    if advapi.GetTokenInformation(token,11,None,0,ctypes.byref(size)) or ctypes.get_last_error()!=122 or not 4<=size.value<=65536:
        raise RuntimeError("Cannot size broker fixture token restricting SIDs")
    restrictions=ctypes.create_string_buffer(size.value)
    if not advapi.GetTokenInformation(token,11,restrictions,size.value,ctypes.byref(size)):
        raise ctypes.WinError(ctypes.get_last_error())
    return scalar(8),scalar(20),ctypes.c_uint32.from_buffer(restrictions).value

def require_ordinary_broker_token(advapi,token):
    state=broker_token_state(advapi,token)
    if state!=(1,0,0): # TokenPrimary, !TokenIsElevated, no restricting SIDs
        raise RuntimeError(f"Broker rejection requires an actual ordinary primary token; type/elevated/restricting-SIDs={state}")

def broker_token_information(advapi,token,kind):
    size=ctypes.c_uint32()
    if advapi.GetTokenInformation(token,kind,None,0,ctypes.byref(size)) or ctypes.get_last_error()!=122 or not 4<=size.value<=65536:
        raise RuntimeError(f"GetTokenInformation({kind}) sizing failed for broker fixture")
    data=ctypes.create_string_buffer(size.value)
    if not advapi.GetTokenInformation(token,kind,data,size.value,ctypes.byref(size)):
        raise ctypes.WinError(ctypes.get_last_error())
    return data

def broker_token_integrity(advapi,token):
    from ctypes import wintypes as w
    integrity=broker_token_information(advapi,token,25)
    sid=ctypes.c_void_p.from_buffer(integrity).value
    advapi.GetSidSubAuthorityCount.argtypes=[w.LPVOID]
    advapi.GetSidSubAuthorityCount.restype=ctypes.POINTER(w.BYTE)
    advapi.GetSidSubAuthority.argtypes=[w.LPVOID,w.DWORD]
    advapi.GetSidSubAuthority.restype=ctypes.POINTER(w.DWORD)
    count=advapi.GetSidSubAuthorityCount(sid)[0]
    if not count:raise RuntimeError("Broker fixture integrity SID has no subauthority")
    return advapi.GetSidSubAuthority(sid,count-1)[0]

def protect_private_broker_token(advapi,token):
    """Duplicate only the private LUA token with self/SYSTEM object access."""
    from ctypes import wintypes as w
    class Attributes(ctypes.Structure):
        _fields_=[("length",w.DWORD),("descriptor",w.LPVOID),("inherit",w.BOOL)]
    advapi.ConvertSidToStringSidW.argtypes=[w.LPVOID,ctypes.POINTER(w.LPWSTR)]
    advapi.ConvertSidToStringSidW.restype=w.BOOL
    advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes=[w.LPCWSTR,w.DWORD,ctypes.POINTER(w.LPVOID),ctypes.POINTER(w.DWORD)]
    advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW.restype=w.BOOL
    advapi.DuplicateTokenEx.argtypes=[w.HANDLE,w.DWORD,ctypes.POINTER(Attributes),ctypes.c_int,ctypes.c_int,ctypes.POINTER(w.HANDLE)]
    advapi.DuplicateTokenEx.restype=w.BOOL
    advapi.GetSecurityDescriptorDacl.argtypes=[w.LPVOID,ctypes.POINTER(w.BOOL),ctypes.POINTER(w.LPVOID),ctypes.POINTER(w.BOOL)]
    advapi.GetSecurityDescriptorDacl.restype=w.BOOL
    advapi.SetTokenInformation.argtypes=[w.HANDLE,ctypes.c_int,w.LPVOID,w.DWORD]
    advapi.SetTokenInformation.restype=w.BOOL
    kernel.LocalFree.argtypes=[w.LPVOID];kernel.LocalFree.restype=w.LPVOID
    user=broker_token_information(advapi,token,1)
    user_sid=ctypes.c_void_p.from_buffer(user).value
    user_text=w.LPWSTR();object_sd=w.LPVOID();default_sd=w.LPVOID();copy=w.HANDLE()
    try:
        if not advapi.ConvertSidToStringSidW(user_sid,ctypes.byref(user_text)):
            raise ctypes.WinError(ctypes.get_last_error())
        # Match CopyWithSelfQuery's self/SYSTEM permissions, without a decoder
        # capability: this remains an ordinary-token rejection fixture.
        object_sddl=f"D:P(A;;0xF01FF;;;SY)(A;;0xF01FF;;;{user_text.value})"
        if not advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW(object_sddl,1,ctypes.byref(object_sd),None):
            raise ctypes.WinError(ctypes.get_last_error())
        attributes=Attributes(ctypes.sizeof(Attributes),object_sd,False)
        if not advapi.DuplicateTokenEx(token,0xF01FF,ctypes.byref(attributes),2,1,ctypes.byref(copy)):
            error=ctypes.get_last_error()
            raise RuntimeError(f"Broker fixture DuplicateTokenEx(private protected primary) failed: Win32={error}") from ctypes.WinError(error)
        default_sddl=f"D:P(A;;GA;;;SY)(A;;GA;;;{user_text.value})"
        if not advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW(default_sddl,1,ctypes.byref(default_sd),None):
            raise ctypes.WinError(ctypes.get_last_error())
        present=w.BOOL();defaulted=w.BOOL();acl=w.LPVOID()
        if not advapi.GetSecurityDescriptorDacl(default_sd,ctypes.byref(present),ctypes.byref(acl),ctypes.byref(defaulted)) or not present or not acl:
            raise RuntimeError("Broker fixture cannot extract private self/SYSTEM default DACL")
        # TOKEN_DEFAULT_DACL is a single ACL pointer. The API copies its bytes.
        if not advapi.SetTokenInformation(copy,6,ctypes.byref(acl),ctypes.sizeof(acl)):
            error=ctypes.get_last_error()
            raise RuntimeError(f"Broker fixture SetTokenInformation(private default DACL) failed: Win32={error}") from ctypes.WinError(error)
        result=copy;copy=w.HANDLE()
        print("Broker fixture private token object: protected exact-user/SYSTEM TOKEN_ALL_ACCESS; default DACL: exact-user/SYSTEM GENERIC_ALL",file=sys.stderr,flush=True)
        return result
    finally:
        if copy:kernel.CloseHandle(copy)
        for memory in (default_sd,object_sd,user_text):
            if memory:kernel.LocalFree(ctypes.cast(memory,w.LPVOID))

def describe_broker_token(advapi,token,stage):
    """Log numeric fixture properties, without identity or token contents."""
    from ctypes import wintypes as w
    state=broker_token_state(advapi,token)
    session=ctypes.c_uint32.from_buffer(broker_token_information(advapi,token,12)).value
    level=broker_token_integrity(advapi,token)
    class Luid(ctypes.Structure):
        _fields_=[("low",w.DWORD),("high",w.LONG)]
    class Privilege(ctypes.Structure):
        _fields_=[("luid",Luid),("attributes",w.DWORD)]
    privileges=broker_token_information(advapi,token,3)
    privilege_count=w.DWORD.from_buffer(privileges).value
    entries=(Privilege*privilege_count).from_buffer(privileges,ctypes.sizeof(w.DWORD))
    advapi.LookupPrivilegeValueW.argtypes=[w.LPCWSTR,w.LPCWSTR,ctypes.POINTER(Luid)]
    advapi.LookupPrivilegeValueW.restype=w.BOOL
    privilege_state=[]
    for name in ("SeImpersonatePrivilege","SeIncreaseQuotaPrivilege","SeAssignPrimaryTokenPrivilege"):
        luid=Luid()
        if not advapi.LookupPrivilegeValueW(None,name,ctypes.byref(luid)):
            raise ctypes.WinError(ctypes.get_last_error())
        matches=[entry.attributes for entry in entries if (entry.luid.low,entry.luid.high)==(luid.low,luid.high)]
        privilege_state.append(f"{name}="+("absent" if not matches else "enabled" if matches[0]&2 else "disabled"))
    diagnostic=(f"Broker fixture {stage}: type={state[0]} elevated={state[1]} restricting-SIDs={state[2]} "
                f"session={session} integrity-RID={level}; {'; '.join(privilege_state)}")
    print(diagnostic,file=sys.stderr,flush=True)
    return diagnostic

def prepare_broker_workspace(advapi,token,temp):
    """Inspect the inherited directory, then atomically create one owned workspace."""
    import re
    from ctypes import wintypes as w
    class Attributes(ctypes.Structure):
        _fields_=[("length",w.DWORD),("descriptor",w.LPVOID),("inherit",w.BOOL)]
    class Mapping(ctypes.Structure):
        _fields_=[("read",w.DWORD),("write",w.DWORD),("execute",w.DWORD),("all",w.DWORD)]
    advapi.GetNamedSecurityInfoW.argtypes=[w.LPWSTR,ctypes.c_int,w.DWORD,w.LPVOID,w.LPVOID,w.LPVOID,w.LPVOID,ctypes.POINTER(w.LPVOID)]
    advapi.GetNamedSecurityInfoW.restype=w.DWORD
    advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW.argtypes=[w.LPVOID,w.DWORD,w.DWORD,ctypes.POINTER(w.LPWSTR),w.LPVOID]
    advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW.restype=w.BOOL
    advapi.AccessCheck.argtypes=[w.LPVOID,w.HANDLE,w.DWORD,ctypes.POINTER(Mapping),w.LPVOID,ctypes.POINTER(w.DWORD),ctypes.POINTER(w.DWORD),ctypes.POINTER(w.BOOL)]
    advapi.AccessCheck.restype=w.BOOL
    advapi.DuplicateTokenEx.argtypes=[w.HANDLE,w.DWORD,w.LPVOID,ctypes.c_int,ctypes.c_int,ctypes.POINTER(w.HANDLE)]
    advapi.DuplicateTokenEx.restype=w.BOOL
    advapi.ConvertSidToStringSidW.argtypes=[w.LPVOID,ctypes.POINTER(w.LPWSTR)]
    advapi.ConvertSidToStringSidW.restype=w.BOOL
    advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes=[w.LPCWSTR,w.DWORD,ctypes.POINTER(w.LPVOID),w.LPVOID]
    advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW.restype=w.BOOL
    kernel.CreateDirectoryW.argtypes=[w.LPCWSTR,ctypes.POINTER(Attributes)];kernel.CreateDirectoryW.restype=w.BOOL
    kernel.LocalFree.argtypes=[w.LPVOID];kernel.LocalFree.restype=w.LPVOID
    user=broker_token_information(advapi,token,1)
    user_text=w.LPWSTR();probe=w.HANDLE();descriptor=w.LPVOID()
    if not advapi.ConvertSidToStringSidW(ctypes.c_void_p.from_buffer(user).value,ctypes.byref(user_text)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        # This token is used only by AccessCheck, never assigned to a thread.
        if not advapi.DuplicateTokenEx(token,8,None,1,2,ctypes.byref(probe)):
            raise ctypes.WinError(ctypes.get_last_error())
        def inspect(path,stage):
            security=w.LPVOID();text=w.LPWSTR()
            error=advapi.GetNamedSecurityInfoW(str(path),1,7,None,None,None,None,ctypes.byref(security))
            if error:raise RuntimeError(f"Broker workspace GetNamedSecurityInfoW({stage}) failed: Win32={error}")
            try:
                if not advapi.ConvertSecurityDescriptorToStringSecurityDescriptorW(security,1,4,ctypes.byref(text),None):
                    raise ctypes.WinError(ctypes.get_last_error())
                acl=text.value.replace(user_text.value,"<exact-user>")
                acl=re.sub(r"S-1-5-5-\d+-\d+","<logon-SID>",acl)
                acl=re.sub(r"S-\d+(?:-\d+)+","<other-SID>",acl)
                mapping=Mapping(0x120089,0x120116,0x1200a0,0x1f01ff)
                privileges=ctypes.create_string_buffer(4096);size=w.DWORD(len(privileges));granted=w.DWORD();allowed=w.BOOL()
                # FILE_ADD_FILE: the access required to create the worker report.
                ok=advapi.AccessCheck(security,probe,2,ctypes.byref(mapping),privileges,ctypes.byref(size),ctypes.byref(granted),ctypes.byref(allowed))
                error=0 if ok else ctypes.get_last_error()
                print(f"Broker workspace {stage}: DACL={acl[:4096]}; AccessCheck(FILE_ADD_FILE) API-Win32={error} allowed={int(bool(allowed.value))} granted=0x{granted.value:x} (DACL check only)",file=sys.stderr,flush=True)
                if not ok:raise RuntimeError(f"Broker workspace AccessCheck({stage}) failed: Win32={error}")
                return bool(allowed.value)
            finally:
                if text:kernel.LocalFree(ctypes.cast(text,w.LPVOID))
                kernel.LocalFree(security)
        parent=pathlib.Path(temp).resolve()
        inspect(parent,"inherited parent before private creation")
        workspace=parent/("ordinary-worker-"+uuid.uuid4().hex)
        # The supplied temporary parent is read-only. No existing path has its
        # ACL changed. Protect only this new directory, at its atomic creation.
        sddl=f"O:{user_text.value}D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;{user_text.value})S:(ML;OICI;NW;;;ME)"
        if not advapi.ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl,1,ctypes.byref(descriptor),None):
            raise ctypes.WinError(ctypes.get_last_error())
        attributes=Attributes(ctypes.sizeof(Attributes),descriptor,False)
        if not kernel.CreateDirectoryW(str(workspace),ctypes.byref(attributes)):
            error=ctypes.get_last_error()
            raise RuntimeError(f"Broker workspace CreateDirectoryW(protected owned directory) failed: Win32={error}") from ctypes.WinError(error)
        if not inspect(workspace,"owned exact-user/SYSTEM directory"):
            raise RuntimeError("Broker worker token cannot create its report in the owned directory")
        return workspace
    finally:
        if descriptor:kernel.LocalFree(descriptor)
        if probe:kernel.CloseHandle(probe)
        kernel.LocalFree(ctypes.cast(user_text,w.LPVOID))

def broker_worker_output(path):
    """Bound diagnostics even if a child emits unexpectedly verbose errors."""
    if not path.exists():return "No worker stdout/stderr file"
    with path.open("rb") as stream:
        stream.seek(0,2);size=stream.tell();stream.seek(max(0,size-65536))
        return f"worker stdout/stderr ({size} bytes; last 65536):\n"+stream.read(65536).decode("utf-8",errors="replace")

def check_broker_ordinary_token(exe):
    """Run only the fixed rejection request, after checking this process token."""
    advapi=broker_token_api()
    token=ctypes.c_void_p()
    if not advapi.OpenProcessToken(kernel.GetCurrentProcess(),0x0008,ctypes.byref(token)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        diagnostic=describe_broker_token(advapi,token,"actual caller")
        require_ordinary_broker_token(advapi,token)
    finally:kernel.CloseHandle(token)
    args=["--guest","f731ac48-403a-4c16-9c20-85cb29dbd3a7","27458","root","*",
          "--volume-prefix","BrokerDenied","--broker-endpoint","NanaBox.GuestFilesystem.DeniedProbe"]
    result=subprocess.run([exe,*args],capture_output=True,text=True,timeout=15)
    output=(result.stdout or "")+(result.stderr or "")
    if result.returncode!=5:
        raise AssertionError(f"Ordinary token was not rejected by the confined decoder gate: exit={result.returncode}; output={output!r}")
    return diagnostic

def run_broker_ordinary_rejection(exe,temp):
    """Keep elevated CI setup separate from the ordinary-token client probe."""
    from ctypes import wintypes as w
    advapi=broker_token_api()
    source=w.HANDLE();linked=w.HANDLE();private=w.HANDLE()
    if not advapi.OpenProcessToken(kernel.GetCurrentProcess(),0x008b,ctypes.byref(source)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        describe_broker_token(advapi,source,"source")
        if not broker_token_state(advapi,source)[1]:
            check_broker_ordinary_token(exe)
            return
        size=w.DWORD()
        # Some runners return an identification-only impersonation linked token.
        # Never try to promote its impersonation level or assign it to a process.
        got_linked=advapi.GetTokenInformation(source,19,ctypes.byref(linked),ctypes.sizeof(linked),ctypes.byref(size))
        linked_error=0 if got_linked else ctypes.get_last_error()
        print(f"Broker fixture GetTokenInformation(TokenLinkedToken): Win32={linked_error}",file=sys.stderr,flush=True)
        if got_linked and linked:describe_broker_token(advapi,linked,"linked")
        candidate=linked if got_linked and linked and broker_token_state(advapi,linked)==(1,0,0) else None
        selection="linked primary" if candidate is not None else "private caller-derived LUA primary"
        if candidate is None:
            advapi.CreateRestrictedToken.argtypes=[w.HANDLE,w.DWORD,w.DWORD,ctypes.c_void_p,w.DWORD,
                ctypes.c_void_p,w.DWORD,ctypes.c_void_p,ctypes.POINTER(w.HANDLE)]
            advapi.CreateRestrictedToken.restype=w.BOOL
            # LUA_TOKEN removes administrative authority without adding any
            # restricting SID. Only this new, unassigned primary is changed.
            if not advapi.CreateRestrictedToken(source,4,0,None,0,None,0,None,ctypes.byref(private)):
                error=ctypes.get_last_error()
                raise RuntimeError(f"Broker fixture CreateRestrictedToken(LUA_TOKEN) failed: Win32={error}") from ctypes.WinError(error)
            protected=protect_private_broker_token(advapi,private)
            kernel.CloseHandle(private)
            private=protected
            candidate=private
            describe_broker_token(advapi,candidate,"private LUA before integrity")
            # LUA can already report unelevated while retaining high IL.
            # Decide from the actual mandatory-label RID, not TokenElevation.
            if broker_token_integrity(advapi,candidate)>8192:
                class Label(ctypes.Structure):
                    _fields_=[("Sid",w.LPVOID),("Attributes",w.DWORD)]
                advapi.ConvertStringSidToSidW.argtypes=[w.LPCWSTR,ctypes.POINTER(w.LPVOID)]
                advapi.ConvertStringSidToSidW.restype=w.BOOL
                advapi.GetLengthSid.argtypes=[w.LPVOID];advapi.GetLengthSid.restype=w.DWORD
                advapi.SetTokenInformation.argtypes=[w.HANDLE,ctypes.c_int,w.LPVOID,w.DWORD]
                advapi.SetTokenInformation.restype=w.BOOL
                kernel.LocalFree.argtypes=[w.LPVOID];kernel.LocalFree.restype=w.LPVOID
                sid=w.LPVOID()
                if not advapi.ConvertStringSidToSidW("S-1-16-8192",ctypes.byref(sid)):
                    raise ctypes.WinError(ctypes.get_last_error())
                try:
                    label=Label(sid,0x20) # SE_GROUP_INTEGRITY, medium IL
                    if not advapi.SetTokenInformation(candidate,25,ctypes.byref(label),ctypes.sizeof(label)+advapi.GetLengthSid(sid)):
                        error=ctypes.get_last_error()
                        raise RuntimeError(f"Broker fixture SetTokenInformation(medium integrity) failed: Win32={error}") from ctypes.WinError(error)
                finally:kernel.LocalFree(sid)
            if broker_token_integrity(advapi,candidate)>8192:
                raise RuntimeError("Broker fixture private primary retained integrity above medium")
        print(f"Broker fixture selection: {selection}",file=sys.stderr,flush=True)
        describe_broker_token(advapi,candidate,"selected candidate")
        require_ordinary_broker_token(advapi,candidate)

        class StartupInfo(ctypes.Structure):
            _fields_=[("cb",w.DWORD),("reserved",w.LPWSTR),("desktop",w.LPWSTR),("title",w.LPWSTR),
                ("x",w.DWORD),("y",w.DWORD),("xsize",w.DWORD),("ysize",w.DWORD),
                ("xchars",w.DWORD),("ychars",w.DWORD),("fill",w.DWORD),("flags",w.DWORD),
                ("show",w.WORD),("reserved_size",w.WORD),("reserved_data",ctypes.POINTER(w.BYTE)),
                ("stdin",w.HANDLE),("stdout",w.HANDLE),("stderr",w.HANDLE)]
        class ProcessInfo(ctypes.Structure):
            _fields_=[("process",w.HANDLE),("thread",w.HANDLE),("pid",w.DWORD),("tid",w.DWORD)]
        advapi.CreateProcessWithTokenW.argtypes=[w.HANDLE,w.DWORD,w.LPCWSTR,w.LPWSTR,w.DWORD,
            w.LPVOID,w.LPCWSTR,ctypes.POINTER(StartupInfo),ctypes.POINTER(ProcessInfo)]
        advapi.CreateProcessWithTokenW.restype=w.BOOL
        advapi.CreateProcessAsUserW.argtypes=[w.HANDLE,w.LPCWSTR,w.LPWSTR,w.LPVOID,w.LPVOID,w.BOOL,
            w.DWORD,w.LPVOID,w.LPCWSTR,ctypes.POINTER(StartupInfo),ctypes.POINTER(ProcessInfo)]
        advapi.CreateProcessAsUserW.restype=w.BOOL
        kernel.GetExitCodeProcess.argtypes=[w.HANDLE,ctypes.POINTER(w.DWORD)]
        kernel.GetExitCodeProcess.restype=w.BOOL
        kernel.TerminateProcess.argtypes=[w.HANDLE,w.UINT];kernel.TerminateProcess.restype=w.BOOL
        workspace=prepare_broker_workspace(advapi,candidate,temp)
        report=workspace/"ordinary-token-result.txt"
        worker_log=workspace/"worker-output.log"
        python=str(pathlib.Path(sys.executable).resolve())
        command=ctypes.create_unicode_buffer(subprocess.list2cmdline([
            python,"-u",str(pathlib.Path(__file__).resolve()),"--check-broker-ordinary",exe,str(report)]))
        startup=StartupInfo();startup.cb=ctypes.sizeof(startup);process=ProcessInfo()
        directory=str(pathlib.Path(__file__).resolve().parent)
        if private:
            # The candidate is a restricted version of this caller's primary.
            # CreateProcessAsUser exempts that case from SeAssignPrimaryToken
            # and enables its required existing privileges for this call only:
            # https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessasuserw
            api="CreateProcessAsUserW"
            import msvcrt
            class ExtendedStartupInfo(ctypes.Structure):
                _fields_=[("startup",StartupInfo),("attributes",w.LPVOID)]
            kernel.InitializeProcThreadAttributeList.argtypes=[w.LPVOID,w.DWORD,w.DWORD,ctypes.POINTER(ctypes.c_size_t)]
            kernel.InitializeProcThreadAttributeList.restype=w.BOOL
            kernel.UpdateProcThreadAttribute.argtypes=[w.LPVOID,w.DWORD,ctypes.c_size_t,w.LPVOID,ctypes.c_size_t,w.LPVOID,w.LPVOID]
            kernel.UpdateProcThreadAttribute.restype=w.BOOL
            kernel.DeleteProcThreadAttributeList.argtypes=[w.LPVOID]
            attribute_bytes=ctypes.c_size_t()
            sized=kernel.InitializeProcThreadAttributeList(None,1,0,ctypes.byref(attribute_bytes))
            if sized or ctypes.get_last_error()!=122 or not 0<attribute_bytes.value<=65536:
                raise RuntimeError("Cannot size broker worker handle whitelist")
            attribute_list=ctypes.create_string_buffer(attribute_bytes.value)
            if not kernel.InitializeProcThreadAttributeList(attribute_list,1,0,ctypes.byref(attribute_bytes)):
                raise ctypes.WinError(ctypes.get_last_error())
            try:
                # Only these two newly opened handles are inherited by this
                # exact child. No console/global standard handles are changed.
                with worker_log.open("wb") as output, open(os.devnull,"rb") as input_stream:
                    output_handle=msvcrt.get_osfhandle(output.fileno())
                    input_handle=msvcrt.get_osfhandle(input_stream.fileno())
                    os.set_handle_inheritable(output_handle,True)
                    os.set_handle_inheritable(input_handle,True)
                    try:
                        handles=(w.HANDLE*2)(output_handle,input_handle)
                        if not kernel.UpdateProcThreadAttribute(attribute_list,0,0x20002,handles,ctypes.sizeof(handles),None,None):
                            raise ctypes.WinError(ctypes.get_last_error())
                        extended=ExtendedStartupInfo();extended.startup.cb=ctypes.sizeof(extended)
                        extended.startup.flags=0x100 # STARTF_USESTDHANDLES
                        extended.startup.stdin=input_handle
                        extended.startup.stdout=output_handle;extended.startup.stderr=output_handle
                        extended.attributes=ctypes.cast(attribute_list,w.LPVOID)
                        created=advapi.CreateProcessAsUserW(candidate,python,command,None,None,True,0x08080000,
                            None,directory,ctypes.cast(ctypes.byref(extended),ctypes.POINTER(StartupInfo)),ctypes.byref(process))
                        error=0 if created else ctypes.get_last_error()
                    finally:
                        os.set_handle_inheritable(input_handle,False)
                        os.set_handle_inheritable(output_handle,False)
            finally:kernel.DeleteProcThreadAttributeList(attribute_list)
        else:
            api="CreateProcessWithTokenW"
            # This API has no bInheritHandles parameter. Redirect within the
            # interpreter before loading the fixture, using the owned directory.
            bootstrap=('import runpy,sys; sys.stdout=open(sys.argv[1],"w",encoding="utf-8",buffering=1); '
                       'sys.stderr=sys.stdout; sys.argv=sys.argv[2:]; runpy.run_path(sys.argv[0],run_name="__main__")')
            command=ctypes.create_unicode_buffer(subprocess.list2cmdline([python,"-u","-c",bootstrap,
                str(worker_log),str(pathlib.Path(__file__).resolve()),"--check-broker-ordinary",exe,str(report)]))
            created=advapi.CreateProcessWithTokenW(candidate,0,python,command,0x08000000,None,
                directory,ctypes.byref(startup),ctypes.byref(process))
            error=0 if created else ctypes.get_last_error()
        print(f"Broker fixture {api}: Win32={error}; selection={selection}",file=sys.stderr,flush=True)
        if not created:
            raise RuntimeError(f"Broker fixture {api} failed: Win32={error}; selection={selection}") from ctypes.WinError(error)
        try:
            wait=kernel.WaitForSingleObject(process.process,30000)
            if wait!=0:
                # Terminate only the exact private worker created above.
                if not kernel.TerminateProcess(process.process,1):
                    raise ctypes.WinError(ctypes.get_last_error())
                kernel.WaitForSingleObject(process.process,5000)
                raise RuntimeError(f"Ordinary-token broker worker did not finish: wait={wait}; {broker_worker_output(worker_log)}")
            code=w.DWORD()
            if not kernel.GetExitCodeProcess(process.process,ctypes.byref(code)):
                raise ctypes.WinError(ctypes.get_last_error())
            details="No worker report"
            if report.exists():
                with report.open(encoding="utf-8") as stream:details=stream.read(65536)
            if code.value!=0 or not details.startswith("passed\n"):
                raise AssertionError(f"Ordinary-token broker worker failed: exit={code.value}; {details}; {broker_worker_output(worker_log)}")
            print(details.rstrip(),file=sys.stderr,flush=True)
            print(broker_worker_output(worker_log),file=sys.stderr,flush=True)
        finally:
            kernel.CloseHandle(process.thread);kernel.CloseHandle(process.process)
    finally:
        for handle in (private,linked,source):
            if handle:kernel.CloseHandle(handle)

def run_cli_rejections(exe):
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-cli-") as temp:
        mount=str(pathlib.Path(temp)/"mount")
        invalid=[
            ("missing guest arguments",["--guest"]),
            ("malformed runtime GUID",["--guest","not-a-guid","1","TestShare",mount]),
            ("nil runtime GUID",["--guest","00000000-0000-0000-0000-000000000000","1","TestShare",mount]),
            ("parent runtime GUID",["--guest","a42e7cda-d03f-480c-9cc2-a4de20abb878","1","TestShare",mount]),
            ("any runtime GUID",["--guest","ffffffff-ffff-ffff-ffff-ffffffffffff","1","TestShare",mount]),
            ("missing volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix"]),
            ("comma in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad,Alias"]),
            ("semicolon in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad;Alias"]),
            ("slash in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad/Alias"]),
            ("backslash in volume alias",["--test-loopback","1","TestShare",mount,"--volume-prefix","Bad\\Alias"]),
            ("empty ready event",["--test-loopback","1","TestShare",mount,"--ready-event",""]),
            ("duplicate ready event",["--test-loopback","1","TestShare",mount,"--ready-event","NanaBox.Test.Ready.One","--ready-event","NanaBox.Test.Ready.Two"]),
        ]
        for label,args in invalid:
            result=subprocess.run([exe,*args],capture_output=True,text=True,timeout=15)
            if result.returncode==0:
                raise AssertionError(f"Invalid CLI case was accepted: {label}")
            if pathlib.Path(mount).exists():
                raise AssertionError(f"Invalid CLI case created a mount point: {label}")
            print("Rejected invalid CLI case:",label)

        # Broker-backed guest mounts must only run under the confined decoder
        # token. Use a normal, unelevated process token and a valid endpoint
        # name; the client must reject before loading WinFsp, contacting RPC,
        # or creating the mount point.
        run_broker_ordinary_rejection(exe,temp)
        print("Rejected broker mount under ordinary unrestricted token before RPC or mount")

        # Brokered filesystems are NET/UNC volumes; a drive target is not a
        # supported option. Reject it before decoder-token/WinFsp/RPC setup
        # instead of silently ignoring the caller's requested X: target.
        drive_args=["--guest","f731ac48-403a-4c16-9c20-85cb29dbd3a7","27458","root","X:",
                    "--volume-prefix","BrokerDriveDenied","--broker-endpoint","NanaBox.GuestFilesystem.DeniedProbe"]
        result=subprocess.run([exe,*drive_args],capture_output=True,text=True,timeout=15)
        output_text=(result.stdout or "")+(result.stderr or "")
        if result.returncode==0 or "requires '*' as its mount target" not in output_text:
            raise AssertionError(f"Brokered drive-letter target was not explicitly rejected: exit={result.returncode}; output={output_text!r}")
        print("Rejected brokered X: target explicitly before RPC or mount")

def run_ready_event(exe):
    """Require readiness to remain unset until filesystem init completes."""
    server=Server(pause_after_version=True)
    event_name="Local\\NanaBox.Plan9.Ready."+uuid.uuid4().hex
    stop_name="Local\\NanaBox.Plan9.Stop."+uuid.uuid4().hex
    busy_name=stop_name+".Busy"
    ready=kernel.CreateEventW(None,0,0,event_name)
    stop=kernel.CreateEventW(None,0,0,stop_name)
    busy=kernel.CreateEventW(None,0,0,busy_name)
    if not ready or not stop or not busy:
        raise ctypes.WinError(ctypes.get_last_error())
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-ready-") as temp:
        mount=pathlib.Path(temp)/"mount"
        log=pathlib.Path(temp)/"client.log"
        command=[exe,"--test-loopback",str(server.port),"TestShare",str(mount),
                 "--stop-event",stop_name,"--busy-event",busy_name,"--ready-event",event_name]
        process=None
        try:
            with log.open("wb") as output:
                process=subprocess.Popen(command,stdout=output,stderr=subprocess.STDOUT)
                if not server.version_seen.wait(10):
                    raise TimeoutError("Client did not reach gated 9P version negotiation")
                if kernel.WaitForSingleObject(ready,0)!=258:
                    raise AssertionError("Readiness event signaled before 9P initialization was allowed to continue")
                server.release_version.set()
                if kernel.WaitForSingleObject(ready,25000)!=0:
                    raise TimeoutError("Readiness event was not signaled after filesystem initialization")
                if not all(typ in server.calls for typ in (100,104,110,24)):
                    raise AssertionError(f"Ready event preceded 9P root initialization: {server.calls}")
                mount_deadline=time.monotonic()+10
                while not (mount/"hello.txt").exists() and process.poll() is None and time.monotonic()<mount_deadline:
                    time.sleep(.05)
                if not (mount/"hello.txt").exists() or (mount/"hello.txt").read_bytes()!=b"Hello 9P":
                    details=log.read_text(encoding="utf-8",errors="replace")
                    raise AssertionError(f"Filesystem did not become usable after ready event; process={process.poll()}; calls={server.calls}; log={details!r}")
                if not kernel.SetEvent(stop):
                    raise ctypes.WinError(ctypes.get_last_error())
                if process.wait(timeout=20)!=0:
                    raise AssertionError(f"Ready-event test client exited {process.returncode}: {log.read_text(encoding='utf-8',errors='replace')}")
                server.thread.join(10)
                if server.thread.is_alive() or server.error:
                    raise AssertionError(f"Ready-event 9P server did not close cleanly: {server.error!r}")
                deadline=time.monotonic()+10
                while mount.exists() and time.monotonic()<deadline:time.sleep(.1)
                if mount.exists():
                    raise AssertionError("Ready-event test mount remained after stop")
        finally:
            server.release_version.set()
            if process and process.poll() is None:
                kernel.SetEvent(stop)
                try:process.wait(timeout=10)
                except subprocess.TimeoutExpired:process.kill();process.wait()
            for handle in (ready,stop,busy):
                if handle:kernel.CloseHandle(handle)
    print("Readiness event remained unset before 9P initialization and signaled after mount init")

def run_invalid_ready_event(exe):
    server=Server()
    missing="Local\\NanaBox.Plan9.Ready.Missing."+uuid.uuid4().hex
    with tempfile.TemporaryDirectory(prefix="NanaBox9P-ready-invalid-") as temp:
        mount=pathlib.Path(temp)/"mount"
        command=[exe,"--test-loopback",str(server.port),"TestShare",str(mount),"--ready-event",missing]
        result=subprocess.run(command,capture_output=True,text=True,timeout=15)
        if result.returncode==0 or "Cannot open mount control events" not in (result.stdout+result.stderr):
            raise AssertionError(f"Invalid readiness event was not rejected cleanly: exit={result.returncode}; out={result.stdout!r}; err={result.stderr!r}")
        if mount.exists():
            raise AssertionError("Invalid readiness event created a mount point")
        server.thread.join(10)
        if server.thread.is_alive() or server.error or server.calls:
            raise AssertionError(f"Invalid readiness event did not clean up before 9P mount: {server.error!r}; calls={server.calls}")
    print("Invalid readiness event exited without 9P initialization or mount")

def run_slow_drip_exchange_deadline(exe):
    """Require the real loopback client to bound one slowly progressing 9P exchange."""
    server=SlowDripServer(interval=1.0)
    event_name="Local\\NanaBox.Plan9.SlowDrip.Ready."+uuid.uuid4().hex
    ready=kernel.CreateEventW(None,0,0,event_name)
    if not ready:raise ctypes.WinError(ctypes.get_last_error())
    process=None
    try:
        with tempfile.TemporaryDirectory(prefix="NanaBox9P-slow-drip-") as temp:
            mount=pathlib.Path(temp)/"mount"
            log=pathlib.Path(temp)/"client.log"
            command=[exe,"--test-loopback",str(server.port),"TestShare",str(mount),
                     "--ready-event",event_name]
            started=time.monotonic()
            with log.open("wb") as output:
                process=subprocess.Popen(command,stdout=output,stderr=subprocess.STDOUT)
                if not server.request_seen.wait(10):
                    raise TimeoutError("Client did not send the Tversion handshake")
                try:
                    process.wait(timeout=12)
                except subprocess.TimeoutExpired as error:
                    raise AssertionError("Slow-drip Tversion response exceeded the bounded startup window") from error
            elapsed=time.monotonic()-started
            details=log.read_text(encoding="utf-8",errors="replace")
            if process.returncode==0:
                raise AssertionError(f"Client accepted an incomplete slow-drip Tversion response: {details!r}")
            if elapsed>=10:
                raise AssertionError(f"Exchange did not honor the five-second total budget: elapsed={elapsed:.2f}s; log={details!r}")
            if kernel.WaitForSingleObject(ready,0)!=258:
                raise AssertionError("Ready event was signaled before the slow-drip 9P handshake completed")
            if mount.exists():
                raise AssertionError("Slow-drip handshake created a mount point before initialization")
            server.thread.join(3)
            if server.thread.is_alive():
                raise AssertionError("Slow-drip fixture did not observe client transport teardown")
            if server.error:
                raise AssertionError(f"Slow-drip fixture failed before exercising timeout: {server.error!r}")
            if server.sent>=17:
                raise AssertionError(f"Client did not stop the partial response early: sent={server.sent}/17 bytes")
    finally:
        if process and process.poll() is None:
            process.kill()
            process.wait()
        server.thread.join(3)
        kernel.CloseHandle(ready)
    print("Slow-drip 9P response hit the total exchange deadline before mount readiness")

if __name__=="__main__":
    if len(sys.argv)==4 and sys.argv[1]=="--check-broker-ordinary":
        report=pathlib.Path(sys.argv[3])
        print("Broker ordinary-token worker entered Python fixture",file=sys.stderr,flush=True)
        try:
            diagnostic=check_broker_ordinary_token(str(pathlib.Path(sys.argv[2]).resolve()))
            print("Broker ordinary-token worker observed fixed client exit 5",file=sys.stderr,flush=True)
            report.write_text("passed\n"+diagnostic,encoding="utf-8")
        except Exception:
            original=traceback.format_exc()
            print(original,file=sys.stderr,flush=True)
            try:report.write_text(original,encoding="utf-8")
            except OSError:
                print("Broker worker could not write its report:",file=sys.stderr,flush=True)
                traceback.print_exc(file=sys.stderr)
            raise
    elif len(sys.argv)==3 and sys.argv[1]=="--check-read-maps":
        mount=pathlib.Path(sys.argv[2])
        with (mount/"hello.txt").open("rb") as source:
            with mmap.mmap(source.fileno(),0,access=mmap.ACCESS_READ) as mapped:
                assert mapped[:]==b"Hello 9P"
        check_image_section(mount/"image.exe")
    elif len(sys.argv)==3 and sys.argv[1]=="--check-write-map":
        with pathlib.Path(sys.argv[2]).open("r+b") as stream:
            with mmap.mmap(stream.fileno(),0,access=mmap.ACCESS_WRITE) as mapped:
                assert mapped[17003:17122]==(bytes(range(251))*1000)[17003:17122]
                mapped[30001:30004]=b"MAP"
                mapped.flush()
            os.fsync(stream.fileno())
    else:
        binary=str(pathlib.Path(sys.argv[1]).resolve())
        run_cli_rejections(binary)
        run_slow_drip_exchange_deadline(binary)
        run_ready_event(binary)
        run_invalid_ready_event(binary)
        run(binary,False)
        run(binary,True)
        run(binary,False,mappings=True)
        run(binary,True,mappings=True)
        run(binary,True,volume_alias="UniqueAlias")
