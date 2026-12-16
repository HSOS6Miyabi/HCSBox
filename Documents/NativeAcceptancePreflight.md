# Native HCS acceptance: stage first, then authorize one supervised lab session

`NativeAcceptancePreflight.py` is a passive operator tool, not a privileged runner. It
checks a manifest and hashes only the listed files in a new scratch tree. It does not
connect to HCS, enumerate VMs/devices/hosts, download or start binaries, touch networking,
request elevation, grant access, modify inputs, or clean up resources. A successful
invocation means only that the input plan was validated. It cannot produce a live pass.

Create an absolute local directory named `HCSBox-Acceptance-<lowercase UUIDv4 hex>`,
with an `inputs/` directory and UTF-8 `acceptance.json` beside it. Generate a fresh
UUIDv4 (32 hex digits without hyphens) for **each** lab session. Write schema 1:

```json
{
  "schema": 1,
  "lab_id": "ee5c388ca3e046eb86236d85d4575ce8",
  "source_commit": "5b7d0e246ff7cf347888ed4d0d255fa411f0fcf5",
  "inputs": {}
}
```

Copy approved, independently verified assets into the tree. The accepted file roles
are `host_binary`, `windows_boot`, `windows_setup`, `windows_update`, `linux_boot`,
and `linux_guest_tool`. Each is an object with `path` (like `inputs/NanaBox.exe`)
and a lowercase 64-hex `sha256` obtained from a trusted source or a reviewed build
receipt. The hash check does not establish provenance, signatures, version or compatibility.

Add `windows_vm` or `linux_vm` as a string in the form
`HCSBoxAcceptance-<lab_id>-windows_vm` or `HCSBoxAcceptance-<lab_id>-linux_vm`
respectively. They are labels for VMs **to be created**, never selectors for existing
resources. Add `networkd_lab`, `vss_test_volume`, `gpu_pv_lab`, `gpu_dda_lab` or
`dual_host_lab` or `checkpoint_storage_lab` only when there is a distinct reviewed reservation reference of the
form `lab-<lab_id>-<lowercase-kebab-reference>`. Keep the accompanying scoped
inventory and approval separate; a string does not verify hardware or host availability.

Run as an ordinary user, once all planned code is ready:

```sh
python Tests/NativeAcceptancePreflight.py --root <absolute-scratch-root>
python Tests/NativeAcceptancePreflight.Tests.py
```

Read the JSON output before authorizing anything. `skip-missing-prerequisites` is
not a test result. `staged-not-run` is not authorization, device ownership, runner
implementation, or a test result. Exit 2 is invalid/unreadable input. Preflight is
a point-in-time check and does not pin handles or enforce Windows ACLs at use time.

## Later supervised acceptance only

1. Review and approve one bounded session explicitly outside the tool. Confirm
   commit/PE provenance, independently verify the approved boot-media sources,
   recheck path/ACL ownership and hashes, and use pinned/trusted inputs for any tool
   that takes authority. Do not reuse an existing VM, disk, production network,
   host service or unreserved GPU. If approvals, devices, guests, or two suitable
   lab hosts are absent, record a skip with the reason.
2. Provision only dedicated test resources. Journal returned native HCS VM IDs and
   runtime epochs, exact owned files, disposable guest volumes and explicitly lab
   reserved hardware. Fail closed on identity mismatch; neither the plan nor
   a matching name is sufficient authority. No host device operations are driven
   by manifest values.
3. Record guest and native host readback separately for install/update/uninstall,
   post-reload networkd, VSS consistency/restore, GPU workload and cleanup, and
   dual-host native evidence. For dual-host tests, never proceed to cutover when
   the chosen build supports only preflight/inspection.
4. For `stopped-checkpoint-recovery`, also reserve a fixed-volume scratch location (`checkpoint_storage_lab`) and record the exact Windows VM and files. Confirm abandoned preparation leaves the configuration bytes unchanged, refuses metadata drift, retains orphan files without replay, and distinguishes an old deletion hold from modern publication readback. Do not manufacture an ambiguous live merge.
5. Stop and clean only resources with journaled identities and matching ownership;
   verify cleanup and record unresolved state for the operator. Do not report
   success based on fixtures, installer exit alone, staged inputs or skipped gates.

## Continuous integration during development

Pushes to the native-management development branch and its pull requests
run ordinary build and test steps, not runner-level driver setup, live
virtual-disk tests, privileged Linux integration, or hardware acceptance.
If the runner lacks an optional dependency, the affected check reports
deferral. An incomplete guest binary bundle is labeled separately rather
than presented as a complete package. The passive preflight has no
authority to enable the privileged workflow gates or run any of those tests.

## Ordinary WinFsp client builds

To compile the Windows 9P client without installing a driver, download the
official pinned WinFsp 2.2.26323 MSI and extract only the SDK inputs into a new
directory under your user-owned temporary directory:

```powershell
python -B Tests/ExtractWinFspSdk.py --installer $msi --output-directory $sdk
.\GuestTool\BuildWindowsPlan9.ps1 -WinFspSdkDirectory $sdk
```

This does not execute the MSI, add a Windows service or write to the registry.
It does not install a WinFsp DLL or make live mounting tests possible. Actual
WinFsp driver and mount acceptance remain separate, privileged work.

After the separately approved acceptance run, the [offline result verifier](NativeAcceptanceResult.md) can compare operator records with this exact plan. It does not authenticate the observations or run any test.
