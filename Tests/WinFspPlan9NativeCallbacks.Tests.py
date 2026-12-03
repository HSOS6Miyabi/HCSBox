"""Drive the real NativePlan9Filesystem callbacks without creating a WinFsp volume."""
import pathlib
import subprocess
import sys

from WinFspPlan9CallbackEnvironment import callback_environment

from WinFspPlan9Integration import Node, Server


class CallbackServer(Server):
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
        self.unlink_records = []

    def call(self, typ, r):
        if typ == 76:
            saved = r.pos
            parent = self.node(r.get("I"))
            name = r.string()
            flags = r.get("I")
            self.unlink_records.append((parent, name, flags))
            r.pos = saved
        return super().call(typ, r)


def run(executable):
    executable = pathlib.Path(executable).resolve()
    if not executable.is_file():
        raise FileNotFoundError(executable)

    environment = callback_environment(executable)
    server = CallbackServer()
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

    expected_unlinks = [
        (server.target_tree, "item.bin", 0),
        (server.source_tree, "delete-on-close.bin", 0),
    ]
    if server.unlink_records != expected_unlinks:
        rendered = [("target-tree" if parent is server.target_tree else
                     "source-tree" if parent is server.source_tree else "other", name, flags)
                    for parent, name, flags in server.unlink_records]
        raise AssertionError(f"unexpected guest unlink calls: {rendered!r}")

    print("Native WinFsp replace/open-FID callback fixture passed without a mount.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: python Tests/WinFspPlan9NativeCallbacks.Tests.py <test-exe>")
    run(sys.argv[1])
