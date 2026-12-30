# Guest Tool maintenance and serial terminals

> Current source note (2026-12-30): fd1de9a preserves positive pending maintenance evidence across transient unloading/reloading of the same view; a stale or unsuccessful read does not clear it. This is not persistence across a destroyed/recreated view or host restart. See [the current handoff](Handoff-20261230.zh-CN.md) for scoped ordinary tests and outstanding real guest acceptance.

See the [December 2026 acceptance summary](ImplementationStatus.md) and [maintainer handoff](MaintainerHandoff.zh-CN.md) for evidence and remaining work.

## Serial console

Open the running VM's connection window. The terminal buttons **1** and **2**
open COM1 and COM2 in separate Windows Terminal tabs. The video window stays
open. Windows Terminal and its wt.exe app execution alias must be installed.
Enable the corresponding serial console inside the guest to see a login prompt.

On a normal cold boot, HCSBox generates a unique local pipe for each blank COM
field and saves it with the other device settings after startup. Custom paths are
preserved. Resuming saved state retains its device layout. If a different tool
already owns the upstream COM pipe, release that connection before using the
HCSBox terminal. Opening a tab does not terminate existing serial clients.

Press Ctrl+] to detach the terminal. A managed background VM worker owns
its COM relays independently of the connection window. A foreground VM
without that worker retains its window-owned broker. Power transitions
drop offline input; reconnect after the worker exits or its pipe changes.
See [managed serial access](ManagedSerialConsole.md) for discovery,
explicit authorization and revocation.

### Local debugger API

The terminal prints the API path at startup. Connect to that path instead of
opening the virtual UART directly. The path format is
`\\.\pipe\NanaBox.SerialConsole.<16 lowercase hex digits>`.
The suffix is the 64-bit FNV-1a hash of the full upstream pipe path, with ASCII
letters lowercased, encoded in UTF-16LE without a terminator.

For an existing logger, stop its direct UART reader first. Open the matching
terminal, copy the printed API name and configure the logger to use it.
Verify connected on the status channel. A stable name does not imply a
permanent listener. For a foreground-only broker, reopen the terminal after
closing its window. A changed UART path requires updating the logger.
An interactive session shares input with every writer.

The foreground owner can use a normal local process. A SYSTEM worker
requires elevated administrator access or an explicit, local registrar grant.
Remote clients are rejected. Eight raw duplex
clients can share one port, including the terminal. Serial output is broadcast
and input is shared. Avoid concurrent typing or sending secrets while another
client is attached. Output is not replayed to new clients. Slow clients can
be disconnected if they exceed the queue limit.

The optional read-only consumer interface uses the same path with `.status`
appended. It reports `connected`, `waiting` or `paused` with LF delimiters.
Power state notices do not enter the raw byte stream.

PowerShell example for a foreground owner or elevated administrator, using
the printed pipe name without the path prefix. A granted desktop client must
use the specific data/attribute rights described in the managed serial guide;
this example requests broader generic rights.

~~~powershell
$name = Read-Host 'NanaBox.SerialConsole.<suffix>'
$client = [System.IO.Pipes.NamedPipeClientStream]::new('.', $name, 'InOut')
try {
    $client.Connect(3000)
    $buffer = [byte[]]::new(4096)
    while (($n = $client.Read($buffer, 0, $buffer.Length)) -gt 0) {
        [Console]::OpenStandardOutput().Write($buffer, 0, $n)
    }
} finally { $client.Dispose() }
~~~

## Guest Tool

In the running VM's settings open **Guest Tool · Installation and updates**.
Confirm the guest OS and CPU architecture, then choose **One-click install
or update**. A read-only query checks the running guest. A capable agent can
accept an update directly over Hyper-V sockets. If the initial connection
is refused, or an agent reports that it needs a bootstrap, the host prepares
a DVD. It does not run anything inside the guest. A timeout or ambiguous
write does not trigger an automatic retry or fallback to SSH. If a mount
reply is lost, choose **Check installer DVD** (also available in ARM64
DVD-only mode). A matching record from the original runtime owner restores
only the mount acknowledgement; it does not verify the HCS slot or guest
visibility. While the same controls remain open, checking the exact same
DVD also repeats the setup steps for that package (native setup, manual
Windows setup, or Linux). A different DVD or runtime never inherits those
steps. Check inside the guest before explicitly choosing Eject. Missing
records and unconfirmed eject requests do not trigger retries or remove the
staged image. Verify an uncertain request in the original guest before
reopening the controls; the UI guard is not durable across restarts.

The host downloads the matching release asset over HTTPS and checks size
and SHA-256 against the newest published release metadata (including
previews). This is not independent signing. Only use a release you trust.
For Windows x64, media prefers the separate WindowsGuestSetup-x64.zip;
older releases without it retain the legacy install.cmd flow. If the
companion exists but fails verification, installation stops. Updates always
use WindowsGuestTool-x64.zip, never the setup companion.

Use the following controls for explicit checks, recovery or manual setup:

* **Install via SSH** works for systemd Linux guests with a trusted host key,
  non-interactive SSH key access, Python 3 and root or non-interactive sudo.
  Verify the destination before submitting. This installs on the specified SSH
  host, which the hypervisor cannot identify automatically.
* **Mount installer DVD only** attaches a temporary DVD on a free SCSI slot.
  For a clean Windows x64 guest, open HCSBoxGuestToolSetup.exe on the DVD,
  approve UAC and confirm the initial core and network service installation.
  This path does not require or install PowerShell 7. An update-capable launcher can
  update a recognized, default core-and-network installation without changing
  its service settings. It refuses older, customized or incomplete setups.
  For those installs, optional components, or a DVD without the launcher, use
  PowerShell 7 x64 in its default location and run install.cmd. The PowerShell
  CLI remains available.
  For Windows ARM64, select its dedicated [native installer DVD](WindowsArm64GuestSetup.md)
  and open the root `HCSBoxGuestToolSetup.exe` inside the ARM64 guest. The ARM64
  setup package is separate from the x64 DVD and does not enable VSOCK maintenance.
  On Linux, open **Install HCSBox Guest Tool** from the mounted DVD if your
  desktop allows optical-media launchers, then confirm inside the guest.
  If the desktop blocks the launcher, the mount path is user-writable,
  or the guest is headless, use `sudo sh install.sh` in the mounted directory.
  If the guest has no sudo, an administrator can run `sh install.sh` as root. Eject the installer
  before saving execution state. Guest consent is required for this path.
* **Check version and result** queries the running native guest service over Hyper-V sockets.
  The build fingerprint is derived from its executable. Older services need one
  bootstrap via the ISO or Linux SSH before they can accept maintenance requests.
* **One-click install or update** transfers the verified package over VSOCK
  when supported. On Windows x64, maintenance still needs PowerShell 7 in
  the default location. The installed service handles these typed requests,
  without relaunching setup. **Uninstall Guest Tool** requires the removal checkbox. Both launch a separate guest-side job so that replacing
  the service can continue when its connection closes. Acceptance does not
  establish completion. Query again after the service restarts to inspect the
  last maintenance result. With a newer agent and a positive acknowledgement
  carrying a receipt ID, **Check version and result** queries that exact job and
  operation in the same VM runtime. An absent, damaged, or pruned receipt stays
  unknown; the UI will not use the generic last-result value as proof. A
  terminal result reports what the job recorded, not independently verified
  service state or a successful rollback. Older agents keep the version and
  last-recorded status view. After uninstall, verify removal inside the guest.
  A connection failure alone cannot prove successful removal.
  If the upgrade or removal acknowledgement is lost or invalid, or the VM
  runtime changes during submission, the open controls report an unconfirmed
  request and block further writes (including installer media and SSH).
  A version check can read the original runtime only; it does not match a
  generic last-result marker to that operation. Verify inside the original
  guest before reopening these controls or retrying. This guard is in memory,
  not a durable operation receipt across window or host restarts.

A minimal Linux system can successfully answer a VSOCK query without supporting
maintenance. The query reports why when maintenance is unavailable. Bootstrap
older installations via the ISO or SSH to provision the dedicated maintenance
unit, then check the installed version again.

Linux in-guest maintenance requires the portable systemd package backend,
systemctl and Python 3 at /usr/bin/python3, but not systemd-run. The installer
registers an independent `nanabox-guest-maintenance@.service` that continues
after the Guest Tool connection closes. A failed upgrade attempts to restore
the previous managed files and restart the bundle. If the bundle does not
come back, examine the maintenance instance in the guest journal; a failed
rollback leaves its snapshot in the root-only job directory. Manual repair
may be required after interruption or a failed rollback. After uninstall,
check the bundle and maintenance units and owned programs are gone; user
data and maintenance result logs are retained. Windows requires PowerShell 7 in its standard installation path.
No SSH password, arbitrary shell command or guest executable path is part of
the maintenance protocol. The virtualization host is a trusted package source.
