# Native checkpoint subtree deletion integration test

`Tests/NativeCheckpointSubtreeDelete.Integration.ps1` exercises subtree deletion using a synthetic stopped VM and a disposable VHDX. It creates an isolated service and fresh GUID-scoped resources, verifies checkpoint rejection and deletion behavior, and checks disk markers. It does not attach to an existing VM or runtime service.

Use PowerShell 7 on a Windows development host with Hyper-V and the native build tools required by `CheckpointVhdxBranchReadback.Tests.ps1`. The full run requires elevation. Prepare an immutable x64 package containing `NanaBox.exe`, `NanaBox.DesktopHost.exe`, and `package.json`. Obtain the executable SHA256 from an independently trusted build record; the package's own manifest is not the source of the executable pin.

```powershell
# Path/probe preflight only; no package, service, VM, or VHDX operations.
./Tests/NativeCheckpointSubtreeDelete.Integration.ps1 -OutputDirectory $output -PreflightOnly

# Full synthetic stopped-VM integration run.
./Tests/NativeCheckpointSubtreeDelete.Integration.ps1 `
    -Executable $packagedExecutable `
    -ExpectedExecutableSha256 $trustedExecutableSha256 `
    -OutputDirectory $output
```

Outside preflight mode, the executable pin is required and must contain exactly 64 hexadecimal characters. The adjacent manifest must have `Version: 1`, `Architecture: "x64"`, and a `Files` array with one entry each for the two executables. Each entry supplies `Name`, positive byte `Size`, and `SHA256`. Both files must match their manifest size and hash; `NanaBox.exe` must also match the independent caller-supplied pin. Package files and their ancestors must not be reparse points. Validation reads the supplied package without modifying it.

The native installer creates the previously absent protected runtime directory. The test verifies its Administrators/SYSTEM owner and protected DACL, accepts only their explicit inheritable full-control rules, and rejects malformed runtime inventories. Each invocation uses a new GUID; existing protected roots are never repaired or reused. Diagnostics are retained, and failures or pending operation journals preserve generated data for recovery. Successful cleanup removes only the generated resources after unregistering the synthetic VM and removing its isolated service.

A complete real integration run passed before the package guard was generalized to caller-supplied paths and pins. The unchanged test actions and assertions were verified by that run. Separate AST-based checks then executed the revised guard itself: a valid package and independent pin were accepted, while an incorrect pin, missing pin, missing DesktopHost manifest entry, and missing DesktopHost file were rejected. These guard checks do not invoke the integration body or repeat VM and disk operations.
