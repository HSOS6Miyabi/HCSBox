# Manage per-VM power grants from PowerShell

From the HCSBox source checkout, use the supplied `ManageHCSBoxPowerGrants.ps1` from an elevated PowerShell 7
window. It does not elevate itself. It uses the existing native administrator
routes; it does not grant raw runtime control, guest filesystem access, or
access to another VM.

First discover native service registrations and select the returned machine ID,
service name, and service root for the **same** row:

```powershell
.\ManageHCSBoxPowerGrants.ps1 -Executable .\NanaBox.exe -Discover
$vm = @{
    Executable = '.\NanaBox.exe'
    MachineId = '<machine GUID>'
    ServiceName = '<service name>'
    Root = '<service root>'
}
$policy = .\ManageHCSBoxPowerGrants.ps1 @vm -Show
$policy | Select-Object MachineId, ServiceName, Revision
$policy.Grants | Format-Table
```

In the desktop account that should receive access, run `whoami /user` to obtain
its SID. Copy that exact SID rather than using the SID of the account entered
at an administrator prompt. Pick only `Start`, `Stop` (graceful shutdown), or
`StartAndStop`. Use an explicit ISO 8601 expiry in the future, no more than 90
days out. First preview with `-WhatIf`; remove `-WhatIf` to apply.

```powershell
$sid = '<desktop user SID>'
$expires = [DateTimeOffset]::UtcNow.AddDays(7).ToString('yyyy-MM-ddTHH:mm:ssZ')
.\ManageHCSBoxPowerGrants.ps1 @vm -Set -SubjectSid $sid -Permission Stop `
    -ExpiresAt $expires -ExpectedRevision $policy.Revision -WhatIf
```

Set replaces that account's previous grant for the selected VM. Read the
current policy again before revoking and pass that revision:

```powershell
$policy = .\ManageHCSBoxPowerGrants.ps1 @vm -Show
.\ManageHCSBoxPowerGrants.ps1 @vm -Revoke -SubjectSid $sid -ExpectedRevision $policy.Revision
```

If another administrator edits the policy between the read and a change, the
service refuses the stale revision; review the new policy before retrying.
A successful grant only records policy. Delegated operations still require a
supported, authenticated broker route in the running service.
