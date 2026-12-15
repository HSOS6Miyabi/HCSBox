[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$ScratchParent = [IO.Path]::GetTempPath(),
    [switch]$RequireStandardUser
)
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Run this test with PowerShell 7.' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$admin = ([Security.Principal.WindowsPrincipal]::new($identity)).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if ($RequireStandardUser -and $admin) { throw 'Use a normal, non-elevated PowerShell for this test.' }
$exe = (Get-Item -LiteralPath $Executable).FullName
$root = Join-Path ([IO.Path]::GetFullPath($ScratchParent)) ('HCSBox-ConfigTest-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
try {
    # Pin the fixture to the real effective caller, SYSTEM and Administrators.
    # A CI sandbox may have additional inherited write grants on children.
    $acl = Get-Acl -LiteralPath $root
    $acl.SetAccessRuleProtection($true, $false)
    $sids = @($identity.User, [Security.Principal.SecurityIdentifier]::new('S-1-5-18'),
        [Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
    foreach ($sid in $sids) {
        $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
            $sid, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow'))
    }
    Set-Acl -LiteralPath $root -AclObject $acl

    function Invoke-Check([string]$Source,[string]$Report) {
        $info = [Diagnostics.ProcessStartInfo]::new($exe)
        $info.UseShellExecute = $false
        $info.WorkingDirectory = $root
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        foreach ($argument in @('--check-config', $Source, $Report)) {
            $info.ArgumentList.Add($argument)
        }
        $process = [Diagnostics.Process]::Start($info)
        try {
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            if (!$process.WaitForExit(20000)) {
                $process.Kill()
                throw 'The read-only configuration check timed out.'
            }
            [pscustomobject]@{ ExitCode=$process.ExitCode; Stderr=$stderr.GetAwaiter().GetResult();
                Stdout=$stdout.GetAwaiter().GetResult() }
        } finally { $process.Dispose() }
    }

    $source = Join-Path $root 'test configuration.7b'
    $report = Join-Path $root 'result with spaces.json'
    [IO.File]::WriteAllText($source,
        '{"NanaBox":{"Type":"VirtualMachine","Version":1,"GuestType":"Windows","Name":"NoBootFixture","ProcessorCount":1,"MemorySize":512}}',
        [Text.UTF8Encoding]::new($true))
    $before = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
    $status = Invoke-Check $source $report
    if ($status.ExitCode -ne 0) { throw ('Config check failed: code ' + $status.ExitCode + ' stderr: ' + $status.Stderr) }
    $receipt = Get-Content -LiteralPath $report -Raw | ConvertFrom-Json
    if (!$receipt.Success -or !$receipt.RoundTripStable -or $receipt.HostAdmissionChecked -or
        $receipt.StorageContentChecked -or $receipt.ConfigurationModified -or
        $receipt.ScsiDeviceCount -ne 0 -or $receipt.NetworkAdapterCount -ne 0) {
        throw 'No valid read-only configuration receipt.'
    }
    if ($receipt.ConfiguredStorage.Scope -cne 'TypedConfigurationOnly' -or
        $receipt.ConfiguredStorage.NativePropertiesQueried -cne $false -or
        $receipt.ConfiguredStorage.Controllers.Count -ne 1 -or
        $receipt.ConfiguredStorage.Controllers[0].Slots.Count -ne 0 -or
        $null -ne $receipt.ConfiguredStorage.RequestedVmWideQos.IopsMaximum) {
        throw 'The native storage configuration summary is missing or misstates the scope.'
    }
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $before) { throw 'Input was changed.' }
    $receiptHash = (Get-FileHash -LiteralPath $report -Algorithm SHA256).Hash
    if ((Invoke-Check $source $report).ExitCode -eq 0 -or
        (Get-FileHash -LiteralPath $report -Algorithm SHA256).Hash -ne $receiptHash) {
        throw 'An existing report was overwritten.'
    }
    $bad = Join-Path $root 'invalid.7b'
    $badReport = Join-Path $root 'invalid.json'
    [IO.File]::WriteAllText($bad, '{', [Text.UTF8Encoding]::new($false))
    $badStatus = Invoke-Check $bad $badReport
    if ($badStatus.ExitCode -eq 0) { throw 'Invalid configuration was accepted.' }
    $badReceipt = Get-Content -LiteralPath $badReport -Raw | ConvertFrom-Json
    if ($badReceipt.Success -or $badReceipt.Stage -cne 'parse-and-roundtrip-configuration') {
        throw 'The failure did not identify the configuration stage.'
    }
    Write-Output ("Caller-owned configuration check passed (administrative token: " + $admin + ").")
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force
}
