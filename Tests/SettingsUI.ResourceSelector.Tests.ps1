#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$settingsUiPath = Join-Path $PSScriptRoot 'SettingsUI.ps1'
$rendererPath = Join-Path (Join-Path $PSScriptRoot '..') 'NanaBox\VirtualMachineSettingsPage.cpp'
$rendererSource = [IO.File]::ReadAllText($rendererPath)
$tokens = $null
$errors = $null
$scriptAst = [System.Management.Automation.Language.Parser]::ParseFile(
    $settingsUiPath, [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw ($errors | Out-String) }

$functions = @($scriptAst.FindAll({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -eq 'Find-UniqueAutomationIdItem'
}, $true))
if ($functions.Count -ne 1) { throw 'Expected one source helper named Find-UniqueAutomationIdItem.' }
Invoke-Expression $functions[0].Extent.Text

$selectorFunctions = @($scriptAst.FindAll({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and
        $node.Name -eq 'Select-ByGuidSuffix'
}, $true))
if ($selectorFunctions.Count -ne 1) { throw 'Expected one source helper named Select-ByGuidSuffix.' }
$selectorSource = $selectorFunctions[0].Extent.Text
if ($selectorSource -notmatch '\[guid\]::TryParse' -or
    $selectorSource -notmatch 'Find-UniqueAutomationIdItem' -or
    $selectorSource -notmatch '\$id\s+\$guid') {
    throw 'GUID selector does not parse the requested ID and call the unique resource matcher.'
}
$matcherSource = $functions[0].Extent.Text
if ($matcherSource -notmatch '\.StartsWith\(\$prefix,\[StringComparison\]::Ordinal\)' -or
    $matcherSource -notmatch '\[guid\]::TryParse\(\$suffix' -or
    $matcherSource -notmatch "ToString\('D'\)" -or
    $matcherSource -notmatch "ToString\('B'\)" -or
    $matcherSource -notmatch 'OrdinalIgnoreCase') {
    throw 'Resource matcher does not enforce a complete control prefix and B/D canonical GUID suffix.'
}
if ($rendererSource -notmatch 'auto Id = Entry\.at\("Id"\)\.get<std::string>\(\);' -or
    $rendererSource -notmatch 'GetAutomationId\(Box\).*L"_"\s*\+\s*winrt::to_hstring\(Id\)') {
    throw 'HCN resource renderer no longer constructs item AutomationId from the raw resource ID.'
}
if ($selectorSource -notmatch 'ToString\(' -or
    $selectorSource -notmatch 'Find-UniqueAutomationIdItem') {
    throw 'GUID selector is not connected to the unique resource-ID matcher.'
}
if (-not ([IO.File]::ReadAllText($settingsUiPath)).Contains('$null = Select-ByGuidSuffix ''HcnResourceComboBox'' $guidedEndpoint.Id')) {
    throw 'HCN endpoint roundtrip does not select by the created resource ID.'
}

$target = [guid]'66d2570e-50cd-428e-b5fa-754e6d2b88ab'
$other = [guid]'1f42e72a-3b9c-4f42-9ec4-0caa5947a006'
$targetText = $target.ToString('D')
$targetBraced = $target.ToString('B').ToUpperInvariant()
$targetItem = [pscustomobject]@{
    Current = [pscustomobject]@{
        AutomationId = 'HcnResourceComboBox_' + $targetBraced
        Name = "Endpoint [managed] — Unknown ($targetBraced)"
    }
}
$otherText = $other.ToString('D')
$otherItem = [pscustomobject]@{
    Current = [pscustomobject]@{
        AutomationId = 'HcnResourceComboBox_' + $otherText
        Name = "Endpoint [managed] — Local ($otherText)"
    }
}

$selected = Find-UniqueAutomationIdItem @($otherItem, $targetItem) 'HcnResourceComboBox' $target
if (-not [object]::ReferenceEquals($selected, $targetItem)) {
    throw 'Selector failed to match a braced renderer GUID when the visible name has an added classification label.'
}
$prefixOnly = [pscustomobject]@{
    Current = [pscustomobject]@{
        AutomationId = 'HcnResourceComboBox_' + $targetText + '_garbage'
        Name = "Endpoint [managed] ($targetText)"
    }
}
if ($null -ne (Find-UniqueAutomationIdItem @($prefixOnly) 'HcnResourceComboBox' $target)) {
    throw 'Selector accepted an AutomationId with trailing text after a valid GUID.'
}
$differentPrefix = [pscustomobject]@{
    Current = [pscustomobject]@{ AutomationId = 'OtherCombo_' + $targetBraced; Name = 'same GUID, wrong control' }
}
if ($null -ne (Find-UniqueAutomationIdItem @($differentPrefix) 'HcnResourceComboBox' $target)) {
    throw 'Selector accepted the right GUID under a different control prefix.'
}
$targetDItem = [pscustomobject]@{
    Current = [pscustomobject]@{ AutomationId = 'HcnResourceComboBox_' + $targetText; Name = 'same GUID in D format' }
}
$duplicateThrown = $false
try { $null = Find-UniqueAutomationIdItem @($targetItem, $targetDItem) 'HcnResourceComboBox' $target }
catch { $duplicateThrown = $_.Exception.Message -like '*Ambiguous resource GUID*' }
if (-not $duplicateThrown) { throw 'Selector did not reject the same GUID duplicated in B and D formats.' }

Write-Output 'SettingsUI resource selector fixture passed: raw braced GUID, D GUID, decorated label, malformed suffix/prefix rejection, and duplicate GUID rejection.'
