# Guest Tool maintenance and serial terminals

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

Press Ctrl+] to detach the terminal. The connection window owns the broker.
During power transitions it retains client connections, drops offline input and
reopens the same upstream pipe. Closing the connection window or changing the
pipe ends the associated broker session.

### Local debugger API

The terminal prints the API path at startup. Connect to that path instead of
opening the virtual UART directly. The path format is
`\\.\pipe\NanaBox.SerialConsole.<16 lowercase hex digits>`.
The suffix is the 64-bit FNV-1a hash of the full upstream pipe path, with ASCII
letters lowercased, encoded in UTF-16LE without a terminator.

For an existing logger, stop its direct UART reader first. Open the matching
terminal, copy the printed API name and configure the logger to use it.
Verify connected on the status channel. A stable name does not imply a
permanent listener. After closing the connection window, reopen the terminal
to recreate the broker. A changed UART path requires updating the logger.
An interactive session shares input with every writer.

The current user can connect from a normal, non-elevated local process.
The broker also allows SYSTEM. Remote clients are rejected. Eight raw duplex
clients can share one port, including the terminal. Serial output is broadcast
and input is shared. Avoid concurrent typing or sending secrets while another
client is attached. Output is not replayed to new clients. Slow clients can
be disconnected if they exceed the queue limit.

The optional read-only consumer interface uses the same path with `.status`
appended. It reports `connected`, `waiting` or `paused` with LF delimiters.
Power state notices do not enter the raw byte stream.

Example for PowerShell, using the printed pipe name without the path prefix.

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

In the running VM's settings open **Guest Tool → Installation and updates**.
Select the guest architecture. The host downloads the matching asset from the
most recently published HCSBox release (including previews) over HTTPS and
checks its size and SHA-256 against GitHub release metadata.

* **Install via SSH** works for systemd Linux guests with a trusted host key,
  non-interactive SSH key access, Python 3 and root or non-interactive sudo.
  Verify the destination before submitting. This installs on the specified SSH
  host, which the hypervisor cannot identify automatically.
* **Mount installer ISO** attaches a temporary DVD on a free SCSI slot. On
  Windows x64, install PowerShell 7 and run install.cmd on the DVD. On Linux,
  run `sudo sh install.sh` from its mounted directory. Eject the installer
  before saving execution state. Guest consent is required for this path.
* **Check version** queries the running native guest service over Hyper-V sockets.
  The build fingerprint is derived from its executable. Older services need one
  bootstrap via the ISO or Linux SSH before they can accept maintenance requests.
* **Upgrade** transfers the verified package over VSOCK. **Uninstall** requires
  the removal checkbox. Both launch a separate guest-side job so that replacing
  the service can continue when its connection closes. Acceptance does not
  establish completion. Query again after the service restarts to inspect the
  last maintenance result. After uninstall, verify removal inside the guest.
  A connection failure alone cannot prove successful removal.

A minimal Linux system can successfully answer a VSOCK query while lacking the maintenance launcher. Check /usr/bin/systemd-run before scheduling an upgrade. If absent, use the bootstrap installer and verify the installed version separately.

Linux in-guest maintenance requires the systemd package backend, systemd-run
and Python 3. Windows requires PowerShell 7 in its standard installation path.
No SSH password, arbitrary shell command or guest executable path is part of
the maintenance protocol. The virtualization host is a trusted package source.
