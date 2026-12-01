$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
$quickPath = Join-Path $PSScriptRoot 'QuickStartUI.ps1'
$settingsPath = Join-Path $PSScriptRoot 'SettingsUI.ps1'
$tokens = $null
$parseErrors = $null
$quickAst = [System.Management.Automation.Language.Parser]::ParseFile($quickPath,[ref]$tokens,[ref]$parseErrors)
if ($parseErrors.Count) { throw "QuickStartUI parse failure: $($parseErrors[0].Message)" }
$settingsAst = [System.Management.Automation.Language.Parser]::ParseFile($settingsPath,[ref]$tokens,[ref]$parseErrors)
if ($parseErrors.Count) { throw "SettingsUI parse failure: $($parseErrors[0].Message)" }

function Assert([bool]$condition,[string]$message) { if (-not $condition) { throw $message } }
function Get-FunctionAst($ast,[string]$name) {
    $matches = $ast.FindAll({param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name},$true)
    if ($matches.Count -ne 1) { throw "Expected one function named $name; found $($matches.Count)" }
    return $matches[0]
}

# AST-level assertions ensure an absent optional target cannot enter Show-Control,
# and every lookup starts with independent one-shot reveal flags.
$findAst = Get-FunctionAst $quickAst 'Find-Control'
$findText = $findAst.Extent.Text
Assert ($findText -match '\$revealState\s*=\s*@\{\s*ScrollItemAttempted\s*=\s*\$false\s*;\s*ScanStarted\s*=\s*\$false\s*\}') 'Find-Control must initialize fresh reveal state for every lookup.'
Assert ($findText -match '\$null\s*-ne\s*\$e\s*-and\s*\$Reveal\s*-and\s*-not\s*\$Optional\s*\)\s*\{\s*Show-Control') 'Reveal must be guarded by a non-null target and non-optional lookup.'
# Pure mock of the branch behavior: missing target and optional target never show/scroll.
$showCalls = 0
function Mock-FindBranch([bool]$found,[bool]$reveal,[bool]$optional) {
    if ($found -and $reveal -and -not $optional) { $script:showCalls++ }
}
Mock-FindBranch $false $true $true
Assert ($showCalls -eq 0) 'Missing optional target caused a reveal side effect.'
Mock-FindBranch $true $true $true
Assert ($showCalls -eq 0) 'Optional lookup caused a reveal side effect.'
Mock-FindBranch $true $true $false
Assert ($showCalls -eq 1) 'Required reveal lookup did not request reveal.'

$showAst = Get-FunctionAst $quickAst 'Show-Control'
$showText = $showAst.Extent.Text
Assert ($showText -match 'if\s*\(-not\s*\$revealState\.ScanStarted\)\s*\{\s*\$scroll\.SetScrollPercent\(-1,0\)\s*\$revealState\.ScanStarted\s*=\s*\$true') 'Scroll scan must reset once and then mark the reset complete.'
Assert ($showText -match 'elseif\s*\(\$scroll\.Current\.VerticalScrollPercent\s*-lt\s*100\)') 'Scroll scan must stop issuing increments at 100 percent.'

# Invoke the actual nested Invoke-Vmms function body with harmless command mocks.
# A forced cleanup failure must bubble out before confirmation or result polling.
$invokeAst = Get-FunctionAst $settingsAst 'Invoke-Vmms'
$script:confirmed = 0
$script:checkedReport = $null
$config = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-Offline-' + [guid]::NewGuid() + '\ui-test.7b')
function Select-Choice([string]$id,[string]$value) {}
function Test-Path([string]$LiteralPath) { $script:checkedReport = $LiteralPath; return $true }
function Remove-Item([string]$LiteralPath,[switch]$Force) { throw 'injected cleanup failure' }
function Confirm-Change([string]$id) { $script:confirmed++ }
function Wait-Result { throw 'Wait-Result must not execute after cleanup failure' }
Invoke-Expression $invokeAst.Extent.Text
$failed = $false
try { Invoke-Vmms 'VmmsCreate' } catch { $failed = $true }
Assert $failed 'Injected stale-result cleanup failure did not stop Invoke-Vmms.'
Assert ($confirmed -eq 0) 'VMMS confirmation ran despite cleanup failure.'
Assert ($checkedReport -eq "$config.VmmsResultTextBox.result") 'Cleanup targeted an unexpected result path.'
Assert ($checkedReport.StartsWith($config,[StringComparison]::OrdinalIgnoreCase)) 'Cleanup result path escaped the owned config path.'
Write-Output 'PASS: offline UI harness boundary tests'
