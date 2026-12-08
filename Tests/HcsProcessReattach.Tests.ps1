[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$DraftDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$DraftDirectory = [IO.Path]::GetFullPath($DraftDirectory)
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
$draftNative = Join-Path $DraftDirectory 'NanaBox'
$runtimeInclude = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $runtimeInclude 'NanaBox.vcxproj'
$project = [xml](Get-Content -LiteralPath $projectPath -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode -or [string]::IsNullOrWhiteSpace($jsonVersionNode.InnerText)) { throw 'Mile.Json package version was not found.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
$draftRequest = Join-Path $draftNative 'HcsProcessRequest.h'
$draftManager = Join-Path $draftNative 'HcsOwnedProcessManager.h'
$nativeRequest = Join-Path $runtimeInclude 'NativeCheckpointRequest.h'
$template = Join-Path $PSScriptRoot 'HcsProcessReattach.Tests.cpp'
$runner = $PSCommandPath
$inputs = @($draftRequest,$draftManager,$nativeRequest,$template,$runner,(Join-Path $jsonInclude 'Mile.Json.h'))
foreach ($input in $inputs) { if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required process reattach input not found: $input" } }

function Get-ExtractedMethod([string]$Text,[string]$Signature) {
    $start = $Text.IndexOf($Signature,[StringComparison]::Ordinal)
    if ($start -lt 0) { throw "Production method not found for extraction: $Signature" }
    $open = $Text.IndexOf('{',$start)
    if ($open -lt 0) { throw "Production method body not found: $Signature" }
    $depth = 0; $state = 'code'; $i = $open
    while ($i -lt $Text.Length) {
        $ch = $Text[$i]
        if ($state -eq 'string' -or $state -eq 'char') {
            if ($ch -eq '\') { $i += 2; continue }
            if (($state -eq 'string' -and $ch -eq '"') -or ($state -eq 'char' -and $ch -eq "'")) { $state = 'code' }
        } elseif ($state -eq 'line') {
            if ($ch -eq "`n") { $state = 'code' }
        } elseif ($state -eq 'block') {
            if ($ch -eq '*' -and $i + 1 -lt $Text.Length -and $Text[$i + 1] -eq '/') { $state = 'code'; $i += 2; continue }
        } else {
            if ($ch -eq '"') { $state = 'string' }
            elseif ($ch -eq "'") { $state = 'char' }
            elseif ($ch -eq '/' -and $i + 1 -lt $Text.Length -and $Text[$i + 1] -eq '/') { $state = 'line'; $i += 2; continue }
            elseif ($ch -eq '/' -and $i + 1 -lt $Text.Length -and $Text[$i + 1] -eq '*') { $state = 'block'; $i += 2; continue }
            elseif ($ch -eq '{') { ++$depth }
            elseif ($ch -eq '}') { --$depth; if ($depth -eq 0) { return $Text.Substring($start,$i-$start+1) } }
        }
        ++$i
    }
    throw "Unbalanced C++ method body: $Signature"
}

$managerText = Get-Content -LiteralPath $draftManager -Raw
$requireCurrent = Get-ExtractedMethod $managerText 'void RequireCurrentProcess(DWORD pid, std::string const& stamp)'
$attachExisting = Get-ExtractedMethod $managerText 'nlohmann::json AttachExisting(ProcessRequest const& request)'
foreach ($contract in @(
        'request.Confirmed', 'HasProcessCreationTimestamp(request.CreateTimestamp)',
        'RequireCurrentProcess(request.ProcessId, request.CreateTimestamp)',
        'Functions.Open(System, session->Pid, GENERIC_ALL, &session->Handle)',
        'RequireCurrentAttachedSession(*session)', 'session->ControlOnly = true',
        'Sessions.emplace(id, std::move(session))',
        'if (session.ControlOnly && (request.Action == ProcessAction::Read || request.Action == ProcessAction::Write ||',
        'request.Action == ProcessAction::CloseInput || request.Action == ProcessAction::Resize)')) {
    if (-not $managerText.Contains($contract)) { throw "Production attach/control-only contract changed: $contract" }
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$pinPath = Join-Path $OutputDirectory 'source-pins.sha256'
$pinsBefore = foreach ($input in $inputs) { $hash = (Get-FileHash -LiteralPath $input -Algorithm SHA256).Hash; "$hash  $input" }
$pinsBefore | Set-Content -LiteralPath $pinPath -Encoding ascii
$generated = Join-Path $OutputDirectory 'HcsProcessReattach.Tests.extracted.cpp'
$sourceText = Get-Content -LiteralPath $template -Raw
$bodies = $requireCurrent + "`r`n`r`n" + $attachExisting
$sourceText = $sourceText.Replace('// EXTRACTED_PRODUCTION_METHODS',$bodies)
if ($sourceText.Contains('EXTRACTED_PRODUCTION_METHODS')) { throw 'Production method extraction placeholder was not replaced.' }
$sourceText | Set-Content -LiteralPath $generated -Encoding utf8NoBOM
$bodyHash = (Get-FileHash -LiteralPath $generated -Algorithm SHA256).Hash
$exe = Join-Path $OutputDirectory 'HcsProcessReattach.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsProcessReattach.Tests.obj'
$includeArgs = @('/I"' + $draftNative + '"','/I"' + $runtimeInclude + '"','/I"' + $jsonInclude + '"') -join ' '
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$batch = Join-Path $OutputDirectory 'build-hcs-process-reattach-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $includeArgs "$generated" /Fo"$obj" /Fe"$exe" /link Ole32.lib WindowsApp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
$buildExit = $LASTEXITCODE
if ($buildExit -ne 0) { throw "HCS process reattach headless checks failed: $buildExit" }

$pinsAfter = foreach ($input in $inputs) { $hash = (Get-FileHash -LiteralPath $input -Algorithm SHA256).Hash; "$hash  $input" }
if (($pinsBefore -join "`n") -ne ($pinsAfter -join "`n")) { throw 'Pinned source changed while compiling the fixture.' }
$receipt = @($pinsAfter) + @("$bodyHash  $generated",("{0}  {1}" -f (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash,$exe))
$receipt | Set-Content -LiteralPath (Join-Path $OutputDirectory 'validation-receipt.sha256') -Encoding ascii
Write-Output "HCS process reattach headless checks passed. Output: $OutputDirectory"
