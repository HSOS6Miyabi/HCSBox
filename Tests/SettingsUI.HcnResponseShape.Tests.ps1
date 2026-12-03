#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$settingsUiPath = Join-Path $PSScriptRoot 'SettingsUI.ps1'
$tokens = $null
$errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile(
    $settingsUiPath, [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw ($errors | Out-String) }

$predicates = @($ast.FindAll({
    param($node)
    if ($node -isnot [System.Management.Automation.Language.ScriptBlockExpressionAst]) { return $false }
    $source = $node.Extent.Text
    return $source -match '\$v\.Properties\.RequestType\s+-eq\s+''Update''' -and
        $source -match '\$v\.Properties\.Settings\.RequestType\s+-eq\s+''Add'''
}, $true))
if ($predicates.Count -lt 2) {
    throw 'Expected the HCN inspect checks to assert both the Update wrapper and nested Add request.'
}

$expected = [pscustomobject]@{
    Success = $true
    Operation = 'HcnInspect'
    Properties = [pscustomobject]@{
        RequestType = 'Update'
        Settings = [pscustomobject]@{ RequestType = 'Add' }
    }
}
$wrongTopLevel = [pscustomobject]@{
    Success = $true
    Operation = 'HcnInspect'
    Properties = [pscustomobject]@{
        RequestType = 'Add'
        Settings = [pscustomobject]@{ RequestType = 'Add' }
    }
}
$wrongNested = [pscustomobject]@{
    Success = $true
    Operation = 'HcnInspect'
    Properties = [pscustomobject]@{
        RequestType = 'Update'
        Settings = [pscustomobject]@{ RequestType = 'Remove' }
    }
}
foreach ($predicateAst in $predicates) {
    $predicate = Invoke-Expression $predicateAst.Extent.Text
    if (-not (& $predicate $expected)) { throw 'HCN inspect predicate rejected the expected Update/Add response.' }
    if (& $predicate $wrongTopLevel) { throw 'HCN inspect predicate accepted top-level Add without the Update wrapper.' }
    if (& $predicate $wrongNested) { throw 'HCN inspect predicate accepted a nested request other than Add.' }
}

Write-Output ("SettingsUI HCN response shape fixture passed: {0} predicates checked against expected and two invalid shapes." -f $predicates.Count)
