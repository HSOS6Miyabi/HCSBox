"""Drive the real NativePlan9Filesystem callbacks without creating a WinFsp volume."""
import errno
import pathlib
import socket
import struct
import subprocess
import sys
import threading
import traceback

from WinFspPlan9CallbackEnvironment import callback_environment

from WinFspPlan9Integration import Message, Node, P, Server


class ExpectedTransportClose(Exception):
    pass


class CallbackServer(Server):
    object_delete_flags = 0x80000000
    # Version 1 advertises atomic rename, pinned clones, and opened-object delete.
    capabilities = b"NBRNAM01" + P("II", 1, 7)

    def __init__(self):
        super().__init__()
        self.root.children.clear()
        self.source = Node(directory=True)
        self.destination = Node(directory=True)
        self.source_tree = Node(directory=True)
        self.target_tree = Node(directory=True)
        self.source_item = Node(contents=b"source-item")
        self.source_delete_on_close = Node(contents=b"source-delete")
        self.target_item = Node(contents=b"old-target-item")
        self.source_tree.children.update({
            "item.bin": self.source_item,
            "delete-on-close.bin": self.source_delete_on_close,
        })
        self.target_tree.children["item.bin"] = self.target_item
        self.source.children["tree"] = self.source_tree
        self.destination.children["tree"] = self.target_tree
        self.root.children.update({"src": self.source, "dst": self.destination})
        self.control = Node(contents=self.capabilities)
        self.attachment = Node(directory=True)
        self.attachment.children.update({"root": self.root, "control": self.control})
        self.opened_fids = set()
        self.first_open_by_node = {}
        self.pinned_clones = {}
        self.unlink_records = []
        self.object_delete_records = []

    def call(self, typ, r):
        if typ == 104:
            fid, afid = r.get("II")
            assert afid == 0xffffffff and r.string() == ""
            assert r.string() == "nanabox-io-v1" and r.get("I") == 0xffffffff
            self.fids[fid] = self.attachment
            return self.attachment.qid()
        if typ == 110:
            saved = r.pos
            fid, clone, count = r.get("IIH")
            r.pos = saved
            reply = super().call(typ, r)
            if count == 0:
                if fid in self.opened_fids:
                    self.pinned_clones[clone] = fid
                elif fid in self.pinned_clones:
                    self.pinned_clones[clone] = self.pinned_clones[fid]
            return reply
        if typ == 12:
            saved = r.pos
            fid, flags = r.get("II")
            if flags == self.object_delete_flags:
                node = self.node(fid)
                original_fid = self.pinned_clones.get(fid)
                self.object_delete_records.append((node, original_fid))
                if original_fid is None or fid in self.opened_fids:
                    raise OSError(9, "Object deletion requires an unopened pinned clone")
                if not self.remove_object(node, self.root):
                    raise OSError(2, "Opened object has no namespace entry")
                del self.pinned_clones[fid]
                self.opened_fids.add(fid)
                return node.qid() + P("I", 0)
            if self.node(fid) is self.control:
                assert flags == 2
            r.pos = saved
            reply = super().call(typ, r)
            self.opened_fids.add(fid)
            self.first_open_by_node.setdefault(self.node(fid), fid)
            return reply
        if typ == 76:
            saved = r.pos
            parent = self.node(r.get("I"))
            name = r.string()
            flags = r.get("I")
            self.unlink_records.append((parent, name, flags))
            r.pos = saved
        if typ == 122:
            raise AssertionError("Native cleanup must use the negotiated object deletion operation")
        return super().call(typ, r)

    def remove_object(self, node, parent):
        for name, child in parent.children.items():
            if child is node:
                if child.directory and child.children:
                    raise OSError(39, "Not empty")
                del parent.children[name]
                return True
            if child.directory and self.remove_object(node, child):
                return True
        return False


class DisconnectOnReaddirServer(CallbackServer):
    """Synthetic peer covering a retryable refusal and a separate disconnect."""
    def __init__(self):
        self.readdir_seen = threading.Event()
        self.readdir_retry_attempts = 0
        super().__init__()
        self.retry_directory = Node(directory=True)
        self.retry_directory.children["available.txt"] = Node(contents=b"ready")
        self.root.children["retry"] = self.retry_directory

    def call(self, typ, r):
        if typ == 40:
            saved = r.pos
            fid, offset, _count = r.get("IQI")
            node = self.node(fid)
            if node is self.retry_directory and offset == 0:
                self.readdir_retry_attempts += 1
                if self.readdir_retry_attempts == 1:
                    raise OSError(errno.EAGAIN, "Directory identity temporarily unavailable")
            if node is self.source:
                self.readdir_seen.set()
                raise ExpectedTransportClose()
            r.pos = saved
        return super().call(typ, r)

    def serve(self):
        try:
            with self.listener.accept()[0] as connection:
                connection.settimeout(30)
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                while True:
                    header = Server.receive(connection, 4)
                    if header is None:
                        break
                    size = struct.unpack("<I", header)[0]
                    assert 7 <= size <= 1024 * 1024
                    request = Message(Server.receive(connection, size - 4))
                    typ, tag = request.get("BH")
                    try:
                        if typ == 120:
                            fid = request.get("I")
                            self.node(fid)
                            del self.fids[fid]
                            body = b""
                        else:
                            body = self.call(typ, request)
                        request.end()
                        reply = typ + 1
                    except ExpectedTransportClose:
                        return
                    except OSError as error:
                        body = P("I", error.errno)
                        reply = 7
                    connection.sendall(P("I", 7 + len(body)))
                    connection.sendall(P("BH", reply, tag) + body)
        except Exception as error:
            self.error = error
            traceback.print_exc()
        finally:
            self.listener.close()


def run(executable):
    executable = pathlib.Path(executable).resolve()
    if not executable.is_file():
        raise FileNotFoundError(executable)

    environment = callback_environment(executable)
    server = DisconnectOnReaddirServer()
    try:
        result = subprocess.run([str(executable), str(server.port)], check=False, timeout=30, env=environment)
        if result.returncode:
            raise AssertionError(f"Native callback fixture exited {result.returncode}")
    finally:
        server.listener.close()
    server.thread.join(5)
    if server.thread.is_alive():
        raise AssertionError("Synthetic 9P server did not stop after callback fixture exit")
    if server.error is not None:
        raise AssertionError(f"Synthetic 9P server failed: {server.error!r}")
    if not server.readdir_seen.is_set():
        raise AssertionError("Native callback did not issue TREADDIR")

    if server.readdir_retry_attempts != 2:
        raise AssertionError("Retryable callback did not restart TREADDIR on the same directory")

    moved_tree = server.destination.children.get("tree")
    if moved_tree is not server.source_tree:
        raise AssertionError("directory rename did not move the source tree into the target name")
    if "tree" in server.source.children:
        raise AssertionError("old source directory name still resolves after rename")
    if moved_tree.children["item.bin"] is not server.source_item:
        raise AssertionError("cleanup of the replaced target deleted the moved source child")
    if bytes(server.source_item.data) != b"moved-source":
        raise AssertionError(f"write through source descendant FID was misplaced: {server.source_item.data!r}")
    if "delete-on-close.bin" in moved_tree.children:
        raise AssertionError("source descendant cleanup did not follow the renamed directory")
    original_fid = server.first_open_by_node[server.source_delete_on_close]
    if server.object_delete_records != [(server.source_delete_on_close, original_fid)]:
        raise AssertionError(
            f"unexpected guest object deletions (QID, source FID): "
            f"{[(node.id, fid) for node, fid in server.object_delete_records]!r}"
        )

    expected_unlinks = [(server.target_tree, "item.bin", 0)]
    if server.unlink_records != expected_unlinks:
        rendered = [("target-tree" if parent is server.target_tree else
                     "source-tree" if parent is server.source_tree else "other", name, flags)
                    for parent, name, flags in server.unlink_records]
        raise AssertionError(f"unexpected guest unlink calls: {rendered!r}")

    print("Native WinFsp replace/open-FID callback fixture passed without a mount.")
    print("Native WinFsp Readdir disconnect status fixture passed without a mount.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: python Tests/WinFspPlan9NativeCallbacks.Tests.py <test-exe>")
    run(sys.argv[1])
