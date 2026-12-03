"""Dispatch real WinFsp Native callbacks against an in-memory loopback 9P server."""
import pathlib
import subprocess
import sys

from WinFspPlan9CallbackEnvironment import callback_environment

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from WinFspPlan9Integration import Server


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: WinFspPlan9NativeReadOnlyCallbacks.Tests.py <fixture-executable>")
    executable = pathlib.Path(sys.argv[1]).resolve()
    if not executable.is_file():
        raise FileNotFoundError(executable)

    environment = callback_environment(executable)
    server = Server()
    try:
        result = subprocess.run(
            [str(executable), str(server.port)],
            capture_output=True,
            text=True,
            timeout=45,
            env=environment,
        )
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        if result.returncode:
            print(f"9P requests: {server.calls}", file=sys.stderr)
            print(f"9P server error: {server.error!r}", file=sys.stderr)
            raise RuntimeError(f"Native readonly callback fixture failed: exit {result.returncode}")
        server.thread.join(timeout=5)
        if server.thread.is_alive():
            raise RuntimeError("loopback 9P server did not stop after callback dispatch")
        if server.error is not None:
            raise RuntimeError(f"loopback 9P server failed: {server.error!r}")
        if server.root.children["hello.txt"].data != b"Hello 9P":
            raise AssertionError("readonly callback changed file contents")
        if server.root.children["hello.txt"].mode != (0o100000 | 0o777):
            raise AssertionError("readonly callback changed file mode")
        if 26 in server.calls:
            raise AssertionError("readonly callback sent Tsetattr to the 9P server")
        print("PASS loopback server observed no readonly metadata mutations")
    finally:
        server.listener.close()
        server.thread.join(timeout=2)


if __name__ == "__main__":
    main()
