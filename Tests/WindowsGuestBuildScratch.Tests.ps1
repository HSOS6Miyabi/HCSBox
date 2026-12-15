#requires -Version 7.0
$ErrorActionPreference = 'Stop'
$source = Join-Path $PSScriptRoot '../GuestTool/BuildWindowsGuestTool.ps1'
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($source,[ref]$tokens,[ref]$errors)
if ($errors.Count) { throw ($errors -join "`n") }
$cleanup = $ast.Find({
    param($n)
    $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $n.Name -eq 'Remove-OwnedGuestBuildScratch'
},$false)
if (!$cleanup) { throw 'Missing scratch cleanup helper' }
. ([scriptblock]::Create($cleanup.Extent.Text))

$script:target = 'synthetic-build-leaf'
$script:tries = 0
$script:waits = 0
$script:failUntil = 2
$script:reparse = $false

function Get-Item {
    [CmdletBinding()]
    param([string]$LiteralPath,[switch]$Force)
    if ($LiteralPath -cne $script:target) { throw 'Looked outside the build leaf' }
    $attributes = if ($script:reparse) { [IO.FileAttributes]::ReparsePoint } else { [IO.FileAttributes]::Directory }
    return [pscustomobject]@{ PSIsContainer=$true; Attributes=$attributes }
}
function Remove-Item {
    [CmdletBinding()]
    param([string]$LiteralPath,[switch]$Recurse,[switch]$Force)
    if ($LiteralPath -cne $script:target -or !$Recurse -or !$Force) { throw 'Unexpected cleanup arguments' }
    $script:tries++
    if ($script:tries -le $script:failUntil) { throw 'Synthetic native tool lock' }
}
function Start-Sleep([int]$Milliseconds) { $script:waits++ }

Remove-OwnedGuestBuildScratch $script:target
if ($script:tries -ne 3 -or $script:waits -ne 2) { throw 'A transient lock did not recover' }
$script:reparse = $true
Remove-OwnedGuestBuildScratch $script:target
if ($script:tries -ne 3) { throw 'A reparse directory was traversed' }
$script:reparse = $false
$script:tries = 0
$script:waits = 0
$script:failUntil = 10
Remove-OwnedGuestBuildScratch $script:target
if ($script:tries -ne 6 -or $script:waits -ne 5) { throw 'Cleanup was not bounded' }
'Windows guest build scratch cleanup tests passed.'
