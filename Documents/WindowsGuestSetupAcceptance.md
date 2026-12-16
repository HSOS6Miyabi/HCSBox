# Windows Guest Tool setup: acceptance and release checks

Use disposable guests with no personal data. Record host and guest Windows builds, architecture, elevation level, HCSBox source commit, tag and SHA-256 of the package and launcher. A build, fixture, or service registration alone does not demonstrate a working guest tool.

## Native command-line setup

For default x64 or ARM64 setup, run the matching `HCSBoxGuestToolSetup.exe`
from an already elevated PowerShell session **inside the guest**:

```powershell
$setup = Start-Process -FilePath '.\HCSBoxGuestToolSetup.exe' -ArgumentList '--quiet' -Wait -PassThru
$setup.ExitCode
```

Use `--quiet` as the only argument. It uses the same installer, architecture
check, service ownership checks and rollback as double-click setup. It omits
setup dialogs, not the administrator requirement: if started from a
non-elevated session, Windows may still prompt for UAC before execution. No
PowerShell 7 is needed for native setup. Use the existing administrator
PowerShell installer for custom options or unsupported layouts. This does not
enable remote maintenance or change its dependencies.

- `0`: committed with confirmed service status; an update may preserve a service that was already stopped.
- `2`: committed, but service readiness could not be confirmed. Check Services before retrying.
- `1`: setup failed; inspect the services and files before retrying.
- `87`: unsupported arguments, no setup performed. Windows handles a cancelled elevation separately.

| Gate | What to verify | Release evidence |
| --- | --- | --- |
| Release packaging | Build Windows x64 and ARM64 Guest Tool and launchers. Check both PE machine types and embedded manifest resource #1 (requireAdministrator and uiAccess=false). WindowsGuestTool-x64.zip must contain only the seven allowlisted files plus package.json. Verify WindowsGuestSetup-x64.zip contains the exact root x64 launcher, ARM64 launcher under arm64/, legacy PowerShell entry points, and all other expected members. Validate the root launcher is stored, with matching CRC and sizes in both headers, and its SHA-256 matches the built file. Verify the archive cap and published checksum against the exact final asset. | CI output, member list, exact sizes and SHA-256. |
| Host media | Download by release identity with SHA-256 verification. Generate media from a new ZIP; check that the DVD shows the native x64 launcher and that its bytes match the packaged launcher. Confirm the existing fallback and CLI remain accessible. Repeat with a previous release missing the setup companion; confirm legacy media works. A present but malformed setup companion must fail, never silently fall back. Cancel media creation and try a corrupted archive; no partial or misleading media should be offered. | Screenshots or a directory listing, launcher hashes and exact failure/cancel outcomes. |
| Clean Windows x64 guest | From Explorer on the DVD, run the launcher as a normal user, accept elevation and confirm the install. Verify both original service names, Running state, protected installation path, default optional permissions, and a real guest query from the host; reboot to confirm startup. Repeat on a supported guest without PowerShell 7. | Service and file readback, guest query and post-reboot check. |
| Default graphical update | Install the default core and network services, then run a newer launcher. Verify both services' configuration and prior running state are preserved and their binary version changes. Exercise partial replacement and restart failures in an isolated snapshot; a failed rollback must be reported. | Before/after hashes, exact service configuration, running state and query. |
| Native unattended setup | From an elevated shell inside a disposable guest, run `--quiet` for initial setup and eligible update. Verify no setup dialogs, status and exit codes, service state, and refusal without changes for extra arguments or an unsupported layout. | Exit code and service/file readback; distinguish committed-but-unconfirmed from failed. |
| Cancellation and unsupported installs | Cancel at UAC or setup confirmation. Check a customized service, a partial setup directory and the legacy scheduled task. Each refusal must leave configuration and files unchanged. Exercise the administrator CLI update with optional components in a separate snapshot. | Before/after file hashes and service/task state. |
| Rollback | With a controlled installer failure in an isolated fixture or disposable guest, verify only newly created services/files are rolled back and the failure is reported. Check that refusal to clean fully is explicit and directs the operator to the CLI. | Failure result and cleanup readback, not merely installer exit. |
| ARM64 and other package paths | The direct ISO launcher is x64-only. On native ARM64 Windows use and verify the documented ARM64 package path. Rerun the existing unattended Windows CLI and Linux standalone package checks without changing their supported workflow. | ARM64 native launch/architecture result and unattended installer regression results. |

## Installer intent and lost DVD acknowledgment

Run these in the same disposable lab; they do not add a host restart or a separate elevated session.

1. On clean x64 or ARM64 guests and on guests with the default native services, record that the graphical launcher distinguishes **Install** from **Update**. Cancel each choice and check that both service registrations and the installed files remain unchanged. In a controlled snapshot, change the installation between the prompt and confirmation: an approved install must not become an update, and an approved update must not become an install. Record the refusal and verify no setup files or services were added or replaced by the launcher.
2. On an authenticated Windows x64 guest that advertises native registration inspection, compare the displayed service pair outcome with SCM readback. Verify the version 1 path with an old agent and the optional version 2 ACL evidence with the matching agent. Older, partial, and customized registrations must not be shown as remotely installable. The ACL outcome is about the service objects only, not payload identity, file ACLs, legacy tasks, or ability to update.
3. With a recorded DVD from verified media, suppress only its successful acknowledgment in the lab and select **Check installer DVD**. For the same runtime and exact staged disc, compare the recovered instructions with the initial acknowledgment path; the guest must still confirm the disc is visible. For an unrelated disc, replacement runtime or uncertain eject, do not show the earlier package's instructions or retry eject or mount automatically. Keep exact observation and a cleanup receipt for any test media.

## Manual native uninstall ownership

On disposable guests, verify uninstallation of the default graphical install and
a CLI install with every supported opt-in (default exchange path, clock,
Unicode, checkpoint quiesce, DNS tunneling). Test a single owned native service
remnant; it should be removable without the other service. Test a mixed owned
and foreign pair, an unknown argument or different exchange path, an untrusted
directory ACL, and reparse directories or payloads. Refusal at initial preflight
must leave both registrations and all files untouched. Compare service
registration and files after the supported removal; exchange data must remain.
This is a default-path/known-command ownership check, not executable-signature
verification or an atomic lock over changes made externally to SCM.

The ZIP member fixture checks extraction logic in isolation, not SCM, Explorer,
UAC, the hypervisor's DVD device, or a host-to-guest result. Record unsupported
or unavailable combinations as not verified. Do not publish a new release from
this checklist without release authorization.
