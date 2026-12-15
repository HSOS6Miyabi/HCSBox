#requires -Version 7.0
# Exercises the installer transaction against temporary files and service doubles, never SCM.
$ErrorActionPreference = 'Stop'
$path = Join-Path $PSScriptRoot '../GuestTool/InstallWindowsGuest.ps1'
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($path,[ref]$tokens,[ref]$errors)
if ($errors.Count) { throw ($errors -join "`n") }
$transaction = $ast.Find({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -eq 'Invoke-PreservedServiceUpgrade'
},$false)
if (!$transaction) { throw 'Installer transaction was not found.' }
. ([scriptblock]::Create($transaction.Extent.Text))

function Get-Service([string]$Name) {
    $service = [pscustomobject]@{ Status=$script:fixtureStates[$Name] }
    $service | Add-Member -MemberType ScriptMethod -Name WaitForStatus -Value {
        param($status,$timeout)
        if ($this.Status -ne $status) { throw "Synthetic service failed to reach $status." }
    }
    $service
}
function Stop-Service([string]$Name) { $script:fixtureStates[$Name] = 'Stopped' }
function Start-Service([string]$Name) {
    if ($script:failCore -and $Name -eq 'NanaBoxGuestTool') {
        $script:failCore = $false
        throw 'Synthetic new binary startup failure.'
    }
    $script:fixtureStates[$Name] = 'Running'
}

function Assert-Equal($expected,$actual,[string]$message) {
    if ($expected -cne $actual) { throw "$message (expected $expected, got $actual)" }
}

$root = Join-Path ([IO.Path]::GetTempPath()) ('nanabox-maintenance-fixture-' + [Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($root) | Out-Null
$newBinary = Join-Path $root 'new.exe'
$newUninstaller = Join-Path $root 'new.ps1'
$binary = Join-Path $root 'installed.exe'
$uninstaller = Join-Path $root 'installed.ps1'
try {
    [IO.File]::WriteAllText($newBinary,'new binary')
    [IO.File]::WriteAllText($newUninstaller,'new uninstaller')
    foreach ($scenario in @('Success','Rollback','RollbackWithoutPreviousUninstaller')) {
        [IO.File]::WriteAllText($binary,'old binary')
        if ($scenario -eq 'RollbackWithoutPreviousUninstaller') { [IO.File]::Delete($uninstaller) }
        else { [IO.File]::WriteAllText($uninstaller,'old uninstaller') }
        $script:fixtureStates = @{ NanaBoxGuestNetwork='Stopped'; NanaBoxGuestTool='Running' }
        $script:failCore = $scenario -ne 'Success'
        $failure = $null
        try { Invoke-PreservedServiceUpgrade $newBinary $newUninstaller $binary $uninstaller }
        catch { $failure = $_ }
        if ($scenario -eq 'Success') {
            if ($failure) { throw $failure }
            Assert-Equal 'new binary' ([IO.File]::ReadAllText($binary)) 'New binary installed'
            Assert-Equal 'new uninstaller' ([IO.File]::ReadAllText($uninstaller)) 'New uninstaller installed'
        } else {
            if (!$failure -or $failure.Exception.Message -notmatch 'Synthetic new binary startup failure') {
                throw "Expected original startup error, got $failure"
            }
            Assert-Equal 'old binary' ([IO.File]::ReadAllText($binary)) 'Prior binary restored'
            if ($scenario -eq 'Rollback') {
                Assert-Equal 'old uninstaller' ([IO.File]::ReadAllText($uninstaller)) 'Prior uninstaller restored'
            } elseif ([IO.File]::Exists($uninstaller)) { throw 'Rollback retained a newly created uninstaller.' }
        }
        Assert-Equal 'Running' $script:fixtureStates.NanaBoxGuestTool 'Running core restarted'
        Assert-Equal 'Stopped' $script:fixtureStates.NanaBoxGuestNetwork 'Stopped network left stopped'
        Assert-Equal 0 ([IO.Directory]::GetDirectories($root).Count) 'No recovery scratch leaked'
    }
} finally {
    foreach ($file in @($newBinary,$newUninstaller,$binary,$uninstaller)) { [IO.File]::Delete($file) }
    [IO.Directory]::Delete($root)
}
Write-Host 'Windows Guest Tool: 3 maintenance transaction fixtures passed.'
