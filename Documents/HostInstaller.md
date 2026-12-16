# Install or update the HCSBox desktop package

From an administrator PowerShell, run the installer against an extracted,
independently verified x64 host package:

~~~powershell
.\InstallHCSBox.ps1 -PackageDirectory 'C:\Downloads\HCSBox-package'
~~~

The installer returns the path of the activated version. It checks the complete
manifest and copied payload, flushes the files, and publishes a complete
version under `%ProgramFiles%\HCSBox\Releases\<digest>`. The manifest proves
which bytes belong together; it does not authenticate the package publisher.
Use an official package and verify its published digest before running it.

Desktop and Start Menu shortcuts and the Installed Apps entry point to the
verified version. The installer verifies the shortcut target, working folder
and launch arguments before activation. Existing standard shortcuts can move
with the installation, but a same-name link customized to open a specific VM
or a different working folder is left alone. Rename that link to keep it,
then rerun the installer. The authorized-guest shortcut keeps its restricted
launch argument. Installation preserves pre-existing flat-layout
binaries and older release directories. It does not edit or restart runtime
services, and a service or worker using an older executable keeps that path.
Use the relevant runtime-service update procedure when you intend to move a
service to a new version. This does not guarantee feature parity between a
new manager and an older worker.

Activation records planned and attempted shortcut and registry changes in a
protected local journal. A failed cutover restores only attempted values
whose state still matches its before/after evidence. Recovery can restore an
older installer’s recorded shortcut exactly without adopting it again. After a process exit,
rerun the installer from the same Windows account and shortcut folders to
reconcile an interrupted cutover. If an outside edit or validation failure
prevents readback, it stops and retains the journal and both versions. Delete
neither version nor the journal to force progress. This recovery does not
provide a distributed atomic transaction or guarantee recovery from
filesystem/registry corruption.

Uninstalling an activated version leaves earlier versions, legacy binaries,
VM data and runtime registrations alone. It refuses to remove the active
version while a process or service references it. Installation does not
prune inactive versions or reuse a damaged version directory.

The ordinary, non-elevated `Tests/InstallHCSBox.Tests.ps1` fixture exercises
staging, content verification, side-by-side retention, failure rollback,
interrupted-activation recovery and unrelated-state conflicts. Its synthetic
metadata adapter does not test actual shortcut COM/HKLM updates, Windows
rename or ACLs, service use, or installation on a live host.
