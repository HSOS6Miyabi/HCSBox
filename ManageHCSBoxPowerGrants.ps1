#Requires -Version 7.0
[CmdletBinding(DefaultParameterSetName='Discover', SupportsShouldProcess=$true)]
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory, ParameterSetName='Discover')][switch]$Discover,
    [Parameter(Mandatory, ParameterSetName='Show')][switch]$Show,
    [Parameter(Mandatory, ParameterSetName='Set')][switch]$Set,
    [Parameter(Mandatory, ParameterSetName='Revoke')][switch]$Revoke,
    [Parameter(Mandatory, ParameterSetName='Show')]
    [Parameter(Mandatory, ParameterSetName='Set')]
    [Parameter(Mandatory, ParameterSetName='Revoke')][guid]$MachineId,
    [Parameter(Mandatory, ParameterSetName='Show')]
    [Parameter(Mandatory, ParameterSetName='Set')]
    [Parameter(Mandatory, ParameterSetName='Revoke')][string]$ServiceName,
    [Parameter(Mandatory, ParameterSetName='Show')]
    [Parameter(Mandatory, ParameterSetName='Set')]
    [Parameter(Mandatory, ParameterSetName='Revoke')][string]$Root,
    [Parameter(Mandatory, ParameterSetName='Set')]
    [Parameter(Mandatory, ParameterSetName='Revoke')][string]$SubjectSid,
    [Parameter(Mandatory, ParameterSetName='Set')]
    [Parameter(Mandatory, ParameterSetName='Revoke')][uint64]$ExpectedRevision,
    [Parameter(Mandatory, ParameterSetName='Set')][ValidateSet('Start','Stop','StartAndStop', IgnoreCase=$false)][string]$Permission,
    [Parameter(Mandatory, ParameterSetName='Set')][string]$ExpiresAt
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Scripts/ManagedPowerGrantRequest.ps1')
$selection = $PSCmdlet.ParameterSetName
$request = New-ManagedPowerGrantRequest -Action $selection -MachineId $MachineId -ServiceName $ServiceName -Root $Root -SubjectSid $SubjectSid -ExpectedRevision $ExpectedRevision -Permission $Permission -ExpiresAt $ExpiresAt
if ($selection -in @('Set','Revoke')) {
    $target = "VM $($request.Id), service $($request.ServiceName), account $($request.SubjectSid), revision $ExpectedRevision"
    $operation = if ($Set) {"Grant $Permission until $ExpiresAt"} else {'Revoke managed power grant'}
    if (!$PSCmdlet.ShouldProcess($target, $operation)) { return }
}
if (!$IsWindows) { throw 'Run this command on the Windows HCSBox host.' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
try {
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Open an elevated PowerShell window as an administrator. This command will not elevate itself.'
    }
} finally { $identity.Dispose() }
$exe = (Resolve-Path -LiteralPath $Executable).Path
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Specify the intended HCSBox executable file.' }

# In the elevated account's private profile, not in a shared TEMP directory.
$profileDirectory = [Environment]::GetFolderPath([Environment+SpecialFolder]::LocalApplicationData)
if ([string]::IsNullOrWhiteSpace($profileDirectory)) { throw 'Cannot resolve the elevated account profile.' }
$work = Join-Path $profileDirectory ('HCSBoxPowerGrant-' + [guid]::NewGuid().ToString('N'))
$inputFile = Join-Path $work 'request.json'
$outputFile = Join-Path $work 'response.json'
$null = New-Item -Path $work -ItemType Directory
try {
    [IO.File]::WriteAllText($inputFile, ($request | ConvertTo-Json -Depth 10), [Text.UTF8Encoding]::new($false))
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    foreach ($argument in @('--runtime-service-action',$inputFile,$outputFile)) { $start.ArgumentList.Add($argument) }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if (!$child.WaitForExit(30000)) {
            $child.Kill()
            $null = $child.WaitForExit(5000)
            throw 'Native service action timed out. Read current grants before retrying; the result may already have been committed.'
        }
        $exitCode = $child.ExitCode
    } finally { $child.Dispose() }
    if (!(Test-Path -LiteralPath $outputFile -PathType Leaf)) {
        throw "The HCSBox executable did not return a management response (exit $exitCode)."
    }
    $reply = Get-Content -LiteralPath $outputFile -Raw | ConvertFrom-Json -AsHashtable
    if ($exitCode -ne 0 -or $reply.Success -ne $true) {
        $code = if ($null -ne $reply.HResult) { '0x{0:X8}' -f [uint32]$reply.HResult } else { "exit $exitCode" }
        throw "Native managed power action failed ($code): $($reply.Message)"
    }
    if ($selection -eq 'Discover') {
        if ($reply.UnavailableServices.Count) { Write-Warning ('Unavailable services: ' + ($reply.UnavailableServices -join ', ')) }
        foreach ($machine in $reply.Machines) {
            [pscustomobject]@{Name=$machine.Name;MachineId=$machine.Id;ServiceName=$machine.ServiceName;Root=$machine.Root;State=$machine.State}
        }
    } else {
        ConvertTo-ManagedPowerGrantView -Request $request -Reply $reply
    }
} finally {
    foreach ($file in @($inputFile,$outputFile)) {
        if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file -ErrorAction SilentlyContinue }
    }
    try { [IO.Directory]::Delete($work, $false) } catch { Write-Warning "Could not remove the request workspace: $work" }
}
