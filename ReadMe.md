# HCSBox

[Current maintainer handoff / 当前维护交接与踩坑手册](Documents/Handoff-20261230.zh-CN.md) and [quick index](AGENTS.md) describe the current source and separate ordinary CI/product evidence from live acceptance.

HCSBox is a Windows virtualization manager built on Host Compute System (HCS),
Host Compute Network (HCN), Hyper-V management APIs and XAML Islands. This fork
extends NanaBox with a persistent VM workspace, background runtime management,
host networking, guest integration and capability-gated checkpoints.

[Guest Tool installation, VSOCK maintenance and serial terminal API](Documents/GuestToolMaintenance.md)
covers initial setup, guest package updates, COM1 and COM2 in Windows Terminal,
and simultaneous local debugger access during a guest reboot.

The public product name is **HCSBox**. Existing configuration formats, executable
names, namespaces, service identifiers and storage paths retain their NanaBox
names for compatibility. This project is derived from M2-Team/NanaBox; original
copyright notices and licensing are retained.

- [Source and releases](https://github.com/HSOS6Miyabi/HCSBox)
- [Maintainer handoff and roadmap / 维护交接与待办](Documents/MaintainerHandoff.zh-CN.md)
- [Implementation and acceptance status](Documents/ImplementationStatus.md)
- [Configuration reference](Documents/ConfigurationReference.md)
- [Guest Tool installation](GuestTool/README.md)
- [Guest file access](Documents/GuestFilesystem.md)
- [Switch NAT and DHCP settings](Documents/HostNatDhcpManagement.md)

Recent work includes native demand-driven memory adjustment and a Linux guest
cache-reclaim setting modeled on WSL's DropCache behavior. Cache reclaim is
**disabled by default**, requires explicit guest installation consent, and is
independent of dynamic memory. See the acceptance ledger for current validation
and deployment limits; implemented controls do not imply support on every host.
Advanced unfinished features remain documented rather than presented as complete.

## Download and quick start

Download the [Native277 preview](https://github.com/HSOS6Miyabi/HCSBox/releases/tag/v2.0.1701.0-preview.20261212.2)
from GitHub Releases. The Windows host package is x64; Linux Guest Tool archives
are available separately for amd64 and arm64. Verify downloads against the
release's `SHA256SUMS`.

1. Enable Windows virtualization support and extract the Windows host ZIP.
2. Run `NanaBox.exe` as administrator. The executable keeps its compatibility
   name; the application is HCSBox.
3. Create a VM or add an existing configuration to the workspace. Running and
   registered VMs remain available from the welcome screen.
4. Install the matching [Guest Tool](GuestTool/README.md) for guest integration.
   Guest file access additionally requires WinFsp and explicit per-VM approval;
   see the [desktop installation guide](Documents/GuestFilesystemDesktop.md).

Existing VM registrations are not upgraded by extracting a ZIP. Back up your
configuration and use the documented runtime upgrade workflow when updating an
installed deployment. Guest cache reclaim remains disabled until explicitly
enabled both during installation and in the VM settings.

## Screenshots

These captures show the HCSBox interface with isolated sample configuration.
The sample workspace is empty, and the settings pages contain no private VM
paths, host network identifiers or credentials.

<p align="center">
  <img src="Documents/Screenshots/workspace.png" width="48%" alt="HCSBox virtual machine workspace">
  <img src="Documents/Screenshots/vm-resources.png" width="48%" alt="Grouped VM settings and CPU and memory controls">
</p>
<p align="center"><em>Workspace library and grouped VM resource settings.</em></p>

<p align="center">
  <img src="Documents/Screenshots/network.png" width="48%" alt="Virtual network adapter settings">
  <img src="Documents/Screenshots/graphics.png" width="48%" alt="Graphics and GPU paravirtualization settings">
</p>
<p align="center"><em>Per-VM network options and GPU graphics controls (GPU acceleration is disabled in this sample).</em></p>

<p align="center">
  <img src="Documents/Screenshots/checkpoints.png" width="48%" alt="Native checkpoint management controls">
  <img src="Documents/Screenshots/guest-tools.png" width="48%" alt="Guest Tool maintenance actions">
</p>
<p align="center"><em>Checkpoint management entry point and guest maintenance actions over Hyper-V sockets.</em></p>

<p align="center">
  <img src="Documents/Screenshots/serial-ports.png" width="48%" alt="COM1 and COM2 serial pipe settings">
  <img src="Documents/Screenshots/display-scaling.png" width="48%" alt="Display resolution and scaling controls">
</p>
<p align="center"><em>COM1/COM2 pipe configuration and display scaling options.</em></p>

For guest package updates, VSOCK maintenance and connecting COM1/COM2 in
Windows Terminal, see the [Guest Tool maintenance guide](Documents/GuestToolMaintenance.md).
The current screenshot set does not include a dynamic-memory control page or
an active COM terminal session.

## VM management

- Workspace and recent-VM list, running-VM discovery, connect/start/stop controls.
- Persistent runtime service with configurable automatic start and stop actions.
- Grouped device settings, named network adapters and SCSI controller placement.
- Host virtual-switch and adapter management, with capability-dependent network
  policies and physical uplinks.
- Switch-scoped native DHCP, MAC address reservations and WinNAT configuration
  are under development; see the linked acceptance status before deployment.
- Guest Tool IPv4 editor with actual-MAC targeting and capability-aware options:
  persistent Windows configuration or explicitly acknowledged runtime-only Linux
  static configuration. The new editor is undergoing validation.
- Checkpoint tree, restore and merge/delete operations. Running checkpoint modes
  depend on guest, storage and device capabilities; cold recovery has separate
  acceptance evidence.
- Classic video manual zoom, aspect-preserving automatic scaling and optional
  automatic resolution with fallback for guests that cannot change resolution.
- Demand-driven memory adjustment and default-disabled Linux idle DropCache.

## Platform features

- Based on Host Compute System API as virtualization backend.
- Supports Hyper-V Enhanced Session Mode for Windows Guests.
- Supports Hyper-V Nested Virtualization.
- Supports Hyper-V GPU paravirtualization solution (a.k.a GPU-PV).
- Supports exposing COM ports and physical drives to the virtual machine.
- Supports enabling Secure Boot for virtual machines.
- Uses JSON-based format to support portable virtual machines.
- Source supports MSIX packaging; this preview distributes a portable host ZIP.
- Modernizes the UI with XAML Islands including dark and light mode support.
- Full High DPI and partial Accessibility support.
- Supports full screen mode.
- Multi-language Support: English and Simplified Chinese.
- Enables the relative mouse mode in Windows 11 Version 24H2 or later Host OS.
- Supports the Trusted Platform Module (TPM) 2.0 for virtual machines in Windows
  11 Version 24H2 or later Host OS. (Although Windows Server 2022 introduced
  the related Host Compute System API interfaces, it seems they are not
  implemented.)
- Supports customizing partial System Management BIOS (SMBIOS) information for
  virtual machines.
- Supports cursor confinement with Ctrl+Alt+Left/Right shortcut key to improve
  user experience for some applications. (Press the same shortcut key to release
  cursor confinement.)
- Supports Plan 9 protocol over Hyper-V Socket for both read-only and read/write
  file sharing between host and guest.
- Supports Virtual SMB (SMB over VMBus) for both read-only and read/write file
  sharing between host and guest.
- Supports virtual switch customization suggestions (use customized virtual
  switch, customize name and subnet for the first time to create the virtual
  switch) for each virtual network adapter.
- Supports copying virtual machine screenshots to the clipboard.
- Supports recording virtual machine video to MP4 files. (Audio recording
  requires Windows Server 2022 or later Host OS.)
- Supports switching keyboard navigation redirection at runtime.
- Supports restoring the virtual machine window size to match the configured
  display resolution.

## System Requirements

- Supported Operating Systems:
  - Windows 10, version 2004 (Build 19041) or later
  - Windows Server 2022 (Build 20348) or later
- Supported Platforms:
  - x86 (64-bit)
  - ARM (64-bit)

In general, HCSBox follows the 2025 baseline defined by Kenji Mouri's document,
read [MD23: The baselines of Windows targets for all my open-source projects]
for more information.

[MD23: The baselines of Windows targets for all my open-source projects]: https://github.com/MouriNaruto/MouriDocs/tree/main/docs/23

## Known issues

This preview includes the native UNC truncation and empty-directory deletion
fixes. Their isolated WinFsp checks passed; the complete updated installed
SessionAgent/COM/Hyper-V socket chain remains unverified. Running production
checkpoints with GPU state capture and cross-volume checkpoint placement are
unfinished. Hardware-dependent features such as DDA, physical-disk attachment,
SET and NIC offloads require compatible hardware and are not universally
validated. Intel GPU exposure does not establish successful workload acceleration
on every driver/guest combination. See the [acceptance ledger](Documents/ImplementationStatus.md)
for exact scope. No private guest disks, configurations or credentials are shipped.

- Due to Host Compute System API and Host Compute Network API limitations,
  there are some limitations from them that also apply to HCSBox:
  - HCSBox only supports creating UEFI Class 3 or UEFI without CSM or Hyper-V
    Gen 2 virtual machines.
  - HCSBox needs elevated privilege via UAC.
  - The automatic switch between Enhanced Session Mode and Basic Session Mode
    won't be implemented.
  - You shouldn't put your virtual machine configuration file at the root of
    the drive, or you will encounter an access denied error.
Reference documents for known issues:

- [MD4: Notes for using Host Compute System API](https://github.com/MouriNaruto/MouriDocs/tree/main/docs/4)

## Tips for users who want to only enable Virtual Machine Platform feature

HCSBox automatically configures the certificate that
would normally be configured by the Virtual Machine Management Service but is
not configured when only the Virtual Machine Platform feature is enabled. If
you are using an earlier version, or if automatic configuration fails, execute
the [GenerateVmmsCertificate.ps1](Documents/GenerateVmmsCertificate.ps1) script
(or the copy included in your binary package) when using HCSBox for the first
time or after modifying your computer name.

> PowerShell -NoLogo -NoProfile -NonInteractive -InputFormat None -ExecutionPolicy Bypass "The path of the GenerateVmmsCertificate.ps1"

Also, you are unable to enable TPM support when using HCSBox with the Virtual
Machine Platform feature only.

## Historical upstream roadmap (outside the current delivery plan)

- Future Series (T.B.D.)
  - [ ] Provide tool for Hyper-V vmcx migration. (Suggested by Belleve.)
  - [ ] Add support for setting RDP options with .rdp file. (Suggested by
        awakecoding.)
  - [ ] Add support for connecting virtual machine with MsRdpEx from
        Devolutions. (Suggested by awakecoding.)

## Documents

- [License](License.md)
- [Relevant People](Documents/People.md)
- [Privacy Policy](Documents/Privacy.md)
- [Code of Conduct](CODE_OF_CONDUCT.md)
- [Contributing Guide](CONTRIBUTING.md)
- [Release Notes](Documents/ReleaseNotes.md)
- [Versioning](Documents/Versioning.md)
- [HCSBox Configuration File Reference](Documents/ConfigurationReference.md)
- [My Digital Life Forums](https://forums.mydigitallife.net/threads/88560)
