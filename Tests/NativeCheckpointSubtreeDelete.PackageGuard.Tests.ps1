#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$PackageDirectory,
    [Parameter(Mandatory)][string]$ExpectedExecutableSha256,
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$OutputDirectory
)
$ErrorActionPreference='Stop'
$PackageDirectory=(Resolve-Path -LiteralPath $PackageDirectory -ErrorAction Stop).Path
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
$integrationScript=Join-Path $PSScriptRoot 'NativeCheckpointSubtreeDelete.Integration.ps1'
$tokens=$null;$parseErrors=$null
$integrationAst=[System.Management.Automation.Language.Parser]::ParseFile($integrationScript,[ref]$tokens,[ref]$parseErrors)
if($parseErrors){throw "Integration script AST parse failed: $($parseErrors -join '; ')"}
$guardCandidates=@($integrationAst.EndBlock.Statements|Where-Object{
    $_ -is [System.Management.Automation.Language.IfStatementAst] -and
    $_.Clauses.Count -eq 1 -and
    $_.Clauses[0].Item1.Extent.Text -match '\$PreflightOnly' -and
    $_.Extent.Text -match 'ExpectedExecutableSha256 must be explicitly supplied'
})
if($guardCandidates.Count -ne 1){throw "Expected exactly one top-level package validation guard; found $($guardCandidates.Count)."}
$actualGuard=[scriptblock]::Create($guardCandidates[0].Extent.Text)

function Invoke-ActualGuard([string]$Directory,[string]$Pin){
    $Executable=Join-Path $Directory 'NanaBox.exe'
    $ExpectedExecutableSha256=$Pin
    $PreflightOnly=$false
    . $script:actualGuard
}
function Assert-Rejected([string]$Name,[string]$Directory,[string]$Pin,[string]$MessageFragment){
    $rejected=$false;$message=''
    try{Invoke-ActualGuard $Directory $Pin|Out-Null}
    catch{$rejected=$true;$message=$_.Exception.Message}
    if(-not $rejected){throw "Expected guard rejection for $Name."}
    if($MessageFragment -and $message -notlike "*$MessageFragment*"){throw "Unexpected rejection for ${Name}: $message"}
    $script:checks++
    $safeMessage=if($MessageFragment){$message}else{'Required DesktopHost file was rejected as absent.'}
    $script:results.Add([pscustomobject]@{Case=$Name;Result='Rejected as expected';Message=$safeMessage})
}

$checks=0
$results=[System.Collections.Generic.List[object]]::new()
$manifest=Get-Content -LiteralPath (Join-Path $PackageDirectory 'package.json') -Raw|ConvertFrom-Json -Depth 20
$manifestExe=@($manifest.Files|Where-Object Name -ceq 'NanaBox.exe')
if($manifestExe.Count -ne 1){throw 'Selected package must contain one NanaBox.exe manifest entry.'}
if($ExpectedExecutableSha256 -cne $manifestExe[0].SHA256){throw 'Supplied trusted pin does not match the selected Native166 package manifest.'}

try{
    Invoke-ActualGuard $PackageDirectory $ExpectedExecutableSha256
    $checks++
    $results.Add([pscustomobject]@{Case='correct pin and valid manifest';Result='Accepted';Message='Actual package guard returned without error.'})
}catch{throw "Valid Native166 package was rejected by the actual guard: $($_.Exception.Message)"}

$wrongPin=('0'*64)
if($wrongPin -ceq $ExpectedExecutableSha256){$wrongPin=('1'*64)}
Assert-Rejected 'wrong caller pin' $PackageDirectory $wrongPin 'manifest hash disagrees with the caller-supplied executable pin'
Assert-Rejected 'missing caller pin' $PackageDirectory '' 'ExpectedExecutableSha256 must be explicitly supplied'

New-Item -ItemType Directory -Force -Path $OutputDirectory|Out-Null
$caseRoot=Join-Path $OutputDirectory ('NativeCheckpointPackageGuard-'+[guid]::NewGuid().ToString('N'))
$missingEntryRoot=Join-Path $caseRoot 'MissingHostManifestEntry'
$missingFileRoot=Join-Path $caseRoot 'MissingHostFile'
New-Item -ItemType Directory -Path $missingEntryRoot,$missingFileRoot|Out-Null
foreach($root in @($missingEntryRoot,$missingFileRoot)){
    Copy-Item -LiteralPath (Join-Path $PackageDirectory 'NanaBox.exe') -Destination $root
    Copy-Item -LiteralPath (Join-Path $PackageDirectory 'package.json') -Destination $root
}
Copy-Item -LiteralPath (Join-Path $PackageDirectory 'NanaBox.DesktopHost.exe') -Destination $missingEntryRoot
$changed=Get-Content -LiteralPath (Join-Path $missingEntryRoot 'package.json') -Raw|ConvertFrom-Json -AsHashtable -Depth 20
$changed.Files=@($changed.Files|Where-Object Name -cne 'NanaBox.DesktopHost.exe')
[IO.File]::WriteAllText((Join-Path $missingEntryRoot 'package.json'),($changed|ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($false))
Assert-Rejected 'missing DesktopHost manifest entry' $missingEntryRoot $ExpectedExecutableSha256 'manifest must contain exactly one entry for NanaBox.DesktopHost.exe'
Assert-Rejected 'missing DesktopHost file' $missingFileRoot $ExpectedExecutableSha256 ''

$resultPath=Join-Path $OutputDirectory 'NativeCheckpointSubtreeDelete.PackageGuard.Results.json'
$summary=[pscustomobject]@{Passed=$checks;Failed=0;IntegrationAstParse='Passed';PackageExecutableSHA256=$manifestExe[0].SHA256;Cases=$results.ToArray()}
[IO.File]::WriteAllText($resultPath,($summary|ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($true))
Write-Output "Subtree package guard tests: $checks checks, 0 failures. Results: $resultPath"
