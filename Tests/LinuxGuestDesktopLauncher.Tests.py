"""Exercise launcher UI with fake media and authorization commands; never elevate."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
header = (root / "GuestTool/LinuxGuestDesktopInstaller.h").read_text()
script = header.split('R"shell(', 1)[1].split(')shell";', 1)[0]

with tempfile.TemporaryDirectory(prefix="guest-desktop-") as scratch:
    home = pathlib.Path(scratch)
    media = home / "installer with spaces"
    media.mkdir()
    tools = home / "mock-bin"
    tools.mkdir()

    def mock(name, body):
        p = tools / name
        p.write_text("#!/bin/sh\n" + body + "\n", encoding="ascii")
        p.chmod(0o700)

    for name in ("cat", "dirname"):
        mock(name, f'exec /usr/bin/{name} "$@"')
    mock("stat", "echo 0:755")
    mock("findmnt", "echo 'iso9660 ro'")
    mock("id", "echo 1000")
    (media / "tools.tgz").touch()
    install = media / "install.sh"
    install.write_text("echo invoked\nexit 0\n")
    launcher = media / "launch-install.sh"
    launcher.write_text(script.replace("/usr/sbin:/usr/bin:/sbin:/bin", str(tools)))

    def run(answer, *args):
        return subprocess.run(["/bin/sh", str(launcher), *args], input=answer, cwd=home,
                              text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    assert "No administrator prompt" in run("yes\n").stdout
    mock("pkexec", 'echo pkexec-called; [ "$1" = /bin/sh ] || exit 42; exec "$@"')
    cancel = run("")
    assert cancel.returncode == 0 and "cancelled" in cancel.stdout and "pkexec-called" not in cancel.stdout
    success = run("yes\n")
    assert success.returncode == 0 and all(word in success.stdout for word in ["pkexec-called", "invoked", "setup completed"])
    mock("sudo", "echo sudo-denied; exit 1")
    refused = run("yes\n")
    assert refused.returncode == 1 and "did not complete" in refused.stdout and "pkexec-called" not in refused.stdout
    (tools / "sudo").unlink()
    mock("pkexec", 'echo pkexec-denied; exit 126')
    refusal = run("yes\n")
    assert refusal.returncode == 126 and "exit 126" in refusal.stdout and "invoked" not in refusal.stdout
    mock("findmnt", 'echo "iso9660 ${HCSBOX_MODE:-ro}"')
    mock("pkexec", 'export HCSBOX_MODE=rw; exec "$@"')
    changed = run("yes\n")
    assert changed.returncode == 1 and "protected mount path" in changed.stdout and "invoked" not in changed.stdout
    mock("id", "echo 0")
    install.write_text("echo direct-invoked\nexit 5\n")
    failure = run("y\n")
    assert failure.returncode == 5 and "direct-invoked" in failure.stdout and "setup completed" not in failure.stdout
    mock("findmnt", "echo 'iso9660 rw'")
    blocked = run("yes\n")
    assert blocked.returncode == 1 and "protected mount path" in blocked.stdout and "direct-invoked" not in blocked.stdout

    mock("findmnt", 'echo "iso9660 ${HCSBOX_MODE:-ro}"')
    mock("id", "echo 1000")
    assert "needs Zenity" in run("", "--gui").stdout
    mock("zenity", 'echo "dialog:$1"; exit 0')
    (tools / "pkexec").unlink(missing_ok=True)
    assert "dialog:--error" in run("", "--gui").stdout
    mock("pkexec", 'echo gui-authorize; [ "$1" = --disable-internal-agent ] || exit 41; shift; exec "$@"')
    mock("sudo", "echo forbidden-sudo; exit 42")
    for status in (1, 5):
        mock("zenity", f'echo "dialog:$1"; exit {status}')
        assert "gui-authorize" not in run("", "--gui").stdout
    mock("zenity", 'echo "dialog:$1"; exit 0')
    install.write_text("echo gui-install-invoked\nexit 0\n")
    success = run("", "--gui")
    assert success.returncode == 0 and "dialog:--info" in success.stdout and "gui-install-invoked" in success.stdout
    assert "forbidden-sudo" not in success.stdout
    mock("pkexec", "echo gui-authorize-denied; exit 126")
    denied = run("", "--gui")
    assert denied.returncode == 126 and "dialog:--error" in denied.stdout
    assert "gui-install-invoked" not in denied.stdout and "forbidden-sudo" not in denied.stdout
    mock("pkexec", 'export HCSBOX_MODE=rw; shift; exec "$@"')
    changed = run("", "--gui")
    assert changed.returncode == 1 and "dialog:--error" in changed.stdout and "gui-install-invoked" not in changed.stdout
    mock("pkexec", 'shift; exec "$@"')
    install.write_text("exit 7\n")
    failed = run("", "--gui")
    assert failed.returncode == 7 and "dialog:--error" in failed.stdout

print("PASS: desktop launcher authorization, cancellation, and result feedback")
