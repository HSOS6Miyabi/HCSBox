# GPU-PV guest deployment

GPU assignment, guest kernel support, user-mode libraries and a successful GPU
workload are separate requirements. The GPU settings page exposes the existing
Default, selected-adapter and Mirror policies. Mirror can include multiple
partitionable adapters from different vendors; this does not guarantee that a
particular guest kernel or graphics API can use every adapter. The GPU driver
deployment dialog initializes its source selection from that policy. Default
mode requires an explicit adapter selection for export; it never guesses that the
first enumerated device is the host's boot/default graphics adapter.

The existing live path remains available: host DriverStore and Linux user-mode
libraries are read-only shares. The Windows guest GPU service resolves verified
WDDM CopyToVm mappings and supplemental file allowlists, preserves unrelated or
protected files, and maintains its owned environment registration. The Linux
Plan 9 manager mounts the managed driver/library shares and maintains its owned
loader configuration and login environment. Guest tools still need to be
installed inside the guest. The Windows installation entry remains
`InstallWindowsGpuTool.ps1`; live Linux sharing uses the portable guest package's
explicit Plan 9 option.

## Inspect and export

**Inspect and export GPU driver packages** reads the current selected adapters'
installed SetupAPI/WDDM inventory. Inspection reports package versions, target
architecture and metadata completeness without hashing all driver files. Export
requires the inspected inventory fingerprint. It rereads the official inventory,
copies into a fresh private package under the host's protected common application
data directory, and publishes the manifest only after all file copies and a final
inventory comparison succeed. A driver update during export leaves an incomplete
directory without a complete manifest. It is not automatically retried.

The exporter retains trusted source/target directory handles, rejects untrusted
writers, limits file counts and bytes, hashes while copying, verifies unchanged
source metadata, and flushes files before publishing metadata. A trusted OS
library alias must resolve inside the selected OS source roots. Supplemental
Windows paths are rebuilt from verified Windows-relative WDDM rules; an absolute
inventory string is never a copy authority.

The manifest includes relative filenames, SHA-256, sizes, roles, package versions
and target architecture. It contains no source filesystem root, VM identity,
device-interface identity, credentials or arbitrary install command. Associated
packages without their own reported version are explicitly marked as lacking
version metadata in the inspection result. Local export is not permission to
redistribute vendor files: review the applicable driver/library terms before
sharing a package. No proprietary driver binary is included in this repository.

A Linux export contains matching ELF user-mode files from selected driver
packages and the host's Linux GPU-PV library directory. A complete common
`libdxcore.so`/`libd3d12.so`/`libd3d12core.so` set is required. The complete
installed WSL bridge set is preferred; otherwise a complete system inbox set is
used. The three bridge files always come from one protected source directory;
partial sets are never merged. Vendor shims and tools remain sourced from the
system inbox alongside full selected DriverStore ELF packages. It does not convert a Windows kernel
driver into a Linux driver or add `dxgkrnl` to an appliance kernel. A Windows
export preserves installed driver package data for inspection/offline handling;
it does not claim to perform guest PnP installation. The existing verified Windows
live integration remains the supported automatic mapping path.

## Administrative command line

An elevated command prompt can use the same adapter inventory, inspection and
export operations as the dialog:

```text
NanaBox.exe --gpu-driver-package-action <absolute-request.json> <absolute-new-response.json>
```

Both paths must be ordinary local fixed-volume files under existing directories,
with no directory reparse points. The request is held read-only during the action.
The response must have a `.json` extension and must not already exist; files with
reparse points or hard links are rejected. File ownership and write access must
meet the existing administrative CLI trust checks. This command does not elevate
itself or start a guest.

Requests are UTF-8 JSON objects, limited to 64 KiB and 16 nesting levels. Integer
`Version: 1` is mandatory. Unknown fields and duplicate JSON keys are rejected.
The only actions are the following case-sensitive names:

```json
{"Version":1,"Action":"Adapters"}
```

```json
{"Version":1,"Action":"Inspect","TargetOs":"Linux","Selection":{"All":true,"Devices":[]}}
```

```json
{"Version":1,"Action":"Export","TargetOs":"Linux","Selection":{"All":true,"Devices":[]},"ExpectedInventory":"<Fingerprint from the matching Inspect response>"}
```

The fingerprint placeholder must be replaced with the exact 64 lowercase hex
characters returned by inspection. `TargetOs` accepts `Linux` or `Windows`.
For selected adapters, use `"All":false` and a nonempty `Devices` array containing
`DeviceInterface` values returned by `Adapters` (at most 64 entries). `All:true`
requires an empty array. Use the same target and selection for inspection and
export. A stale fingerprint rejects export; the inventory is checked again before
manifest publication.

Responses use `Version:1` and `Success`. Successful operations retain the existing
UI dispatcher result fields: `Adapters` lists available adapters, `Inspect`
returns `Fingerprint`, and `Export` returns the new package `Directory`, counts
and observations. Exit status is zero only on success. Failures return
`Success:false`, `HResult` and `Error`, with a nonzero exit status. If the response
cannot be safely created or written, a structured error is written to standard
error instead. Keep response files private: adapter responses contain local
device-interface identities and export responses contain local output paths.

Export always creates a fresh package under the protected common application
data `NanaBox.GpuPackages` directory. Requests cannot supply an output root, a
source path, an executable or a guest deployment operation. Failure can retain an
incomplete package without a manifest; inspect it before retrying. The command
uses the production administrator/capability checks, inventory fingerprint,
planner and exporter through the same `RunHostManagement` actions as the UI.

## Linux package installation

Copy the complete exported directory to protected root-owned guest storage. The
native guest tool supplies fixed commands:

```sh
nanabox-guest-tool --inspect-gpu-package /protected/gpu-package
nanabox-guest-tool --stage-gpu-package /protected/gpu-package
nanabox-guest-tool --install-gpu-package /protected/gpu-package
nanabox-guest-tool --recover-gpu-install
nanabox-guest-tool --deactivate-gpu-package
nanabox-guest-tool --gpu-package-status
nanabox-guest-tool --verify-active-gpu-package
nanabox-guest-tool --gpu-package-reference-census PACKAGE_ID MANIFEST_REVISION
```

Read `PackageId` and `ManifestRevision` from the current package status before
requesting a reference census. The same read-only operation is available as
`GuestGpuDeployment` action `Census` with `ExpectedBootId`, `PackageId` and
`ManifestRevision`, and in the installed-package dialog. It verifies and pins
package files, then reports mapped, descriptor and directory references in the
observed PID namespace. Incomplete or busy observations remain visible. It does
not modify registration or projections, does not require the mutation opt-in,
and does not establish vendor ABI compatibility or a successful GPU workload.

The path above is a placeholder, not an installation-specific guest path.
Inspection validates manifest structure, ELF architecture, protected file
identity and every digest without mutating the installation. Staging checks
space before copying to a new immutable package generation. It never replaces
current libraries in place. Activation additionally requires `/dev/dxg`, protected
guest tools and owned writable environment registration locations. Missing kernel
support rejects activation; explicit staging remains useful for a later supported
guest kernel. Architecture identification does not verify libc, dependencies or
the vendor's host/guest ABI contract.

Activation writes the owned loader configuration, login environment and fixed
service environment data, then refreshes the loader cache using the protected
guest Plan 9 tool's fixed cache-refresh action. New processes/login sessions are
required to inherit changed environment. Existing processes keep their mapped
libraries. A durable transaction records old/new package identities before
registration changes. Recovery accepts only exact old/new owned content and the
matching immutable package. Before projection and again before publication, the
tool checks all three files, including the private service `environment` file.
A customized value, unsafe link or empty loader/profile file stops recovery
without replacing that entry. A never-activated store has no service file;
deactivation leaves an empty service file and removes the owned loader and
profile. All three results are read back before advancing the active marker.
Failure retains the journal and package files. Deactivation removes owned
registration, refreshes the loader cache and retains generations because running
processes can still map them. It never kills GPU workloads or deletes a vendor's
system driver files.

Activation also projects authenticated `linux/drivers/<package>/...` files at
their exact `/usr/lib/wsl/drivers/<package>/...` paths. WSL vendor libraries can
open dependencies by absolute DriverStore path, bypassing `LD_LIBRARY_PATH`.
Projection adds root-owned symlinks to the protected owned package; it never
replaces an existing entry and never projects into `/usr/lib/wsl/lib` or replaces
its Microsoft library set. Existing protected regular files are accepted only
after exact ELF, architecture, size and SHA-256 verification and remain foreign.
A different existing file or symlink stops activation and remains untouched.
Each owned link has a durable publication receipt recording the authenticated
target/hash and parent/link device and inode. Interrupted publication resumes
only with those exact identities; conflicts retain the transaction for review.

**Roll back pending registration** reverses the retained registration journal;
interrupted rollback continues through recovery. Projection links and package
files remain available to existing processes. After deactivation, **Retire
selected inactive DriverStore projection** removes only exact receipt-owned
links after a complete idle process-reference observation; changed identities,
active packages, pending transactions, busy references and incomplete process
visibility preserve the links. Retirement journals its intent before removal
and can resume after interruption. It retains package payloads and directories.
Reference observation is a bounded snapshot in the observed PID namespace;
operators must keep workloads stopped throughout retirement.
NVIDIA documents PTX JIT loading directly from the Driver Store in its
[CUDA on WSL performance preview](https://developer.nvidia.com/blog/preview-for-cuda-on-wsl-updated-for-performance/).

Live Plan 9 and offline registration use the same protected cross-process guest
environment lock. Each refuses activation while the other's registration owns
the environment. Disable the live host-driver sharing policy and let managed
shares clean up before activating an offline package. Inspecting or exporting a
package does not silently change the VM's GPU policy or host networking.

## Validation boundary

The guest tools page also provides **Review installed guest GPU packages**.
It reads eight package generations per page, their metadata revisions, active
registration and retained transaction status. Explicit file verification uses
the selected immutable manifest revision and a bounded control-channel budget;
an interrupted verification never reports complete hashes. Local root can use
`--verify-active-gpu-package` without entering a package identifier. It also
checks the loader, shell and service files against the active manifest and reports
`EnvironmentFilesVerified:true` only with no pending transaction. The separate
revision-bound package verification action still checks package files alone.
Registration readback does not verify the loader cache, running processes,
projected DriverStore links, vendor ABI or a GPU workload.

Remote recovery, rollback, deactivation and projection retirement require `AllowGpuManagement` in the protected
installation profile (or the explicit guest service `--allow-gpu-management`
option), disabled by default. They bind to the current guest boot and exact
registration revision and reject active/unconfirmed checkpoint quiescing. The
core service accepts these fixed actions; it does not accept a source path,
executable, arbitrary environment or PID. Registration revisions change on
publication, so a stale request cannot deactivate a later activation cycle.
No purge is provided: retained generations and incomplete staging files remain
available for later explicit maintenance. The current UI never deletes them.

Supervisor observations include recorded process creation ticks. A live service
probe compares the current root-owned installed executable's device/inode and
creation ticks before reporting process identity/liveness. An inaccessible,
reused or changed PID is unverified. A live process is still not proof of protocol
readiness or a GPU workload, and these observations never authorize signalling
published PIDs.

Build and read-only schema/CLI checks do not prove a GPU workload or vendor ABI.
Real activation and GPU exercises belong only in an explicitly isolated guest.
No diagnostic loads a vendor library, runs a vendor utility or opens a GPU device
merely to infer support. The host/guest lifecycle reports distinguish exposure,
configuration, protocol readiness and observed completion.

References: [Microsoft WDDM GPU virtualization](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/gpu-paravirtualization),
[SetupGetInfDriverStoreLocation](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupgetinfdriverstorelocationw),
and [Microsoft Linux GPU compute guidance](https://learn.microsoft.com/en-us/windows/wsl/tutorials/gpu-compute).

## Minimal Linux environment integration

When Plan9 GPU libraries or GPU management are enabled, the portable installer
creates protected profile and loader configuration directories if missing.
It registers marked compatibility blocks in /etc/profile and /etc/ld.so.conf
for systems that do not include their configuration directories automatically.
New login shells receive PATH, LD_LIBRARY_PATH and LIBRARY_PATH entries only
while the GPU library share is mounted through 9p and its managed profile exists.
Existing shell sessions require a new login. Loader registration includes only
the NanaBox GPU configuration files.

Updates preserve unrelated configuration and refuse edited or duplicate managed
blocks. Uninstall removes only unchanged owned blocks; a separately installed
offline GPU package retains its environment integration. This registration does
not establish driver compatibility or prove that a GPU workload succeeds.

On minimal guests without /sbin/ldconfig or /usr/sbin/ldconfig, Plan9 retains
the managed login environment and skips the optional loader cache refresh.
Its status reports an empty GpuLoaderCacheTool; this does not prove that vendor
libraries load or that a GPU workload succeeds. A present tool that fails still
produces an error with its exit status.

## Linux inventory and dependency evidence

Linux package inspection resolves selected adapters through their installed INF
and service packages directly. It does not require Windows CIM associated-file
queries or initialize that Windows-only COM backend. Each selected adapter must
have a loadable, matching-architecture ELF payload in its own installed package;
a complete Microsoft runtime alone is not evidence of vendor GPU support.
Selecting all adapters preserves failures for any selected adapter rather than
silently exporting a different selection.

Inspection reads bounded ELF headers and dynamic metadata without executing
vendor code. It resolves declared dependencies within trusted DriverStore roots,
including exact `/usr/lib/wsl/drivers/<package>/<file>` references. Missing or
ambiguous package candidates fail inspection. Guest system-library dependencies
are reported separately as unverified; dynamically loaded dependencies and a
successful GPU workload remain unverified. Export rechecks the same target-aware
inventory fingerprint before copying. This inventory work does not by itself
validate the live Plan 9 mount path or install a guest kernel GPU driver.
