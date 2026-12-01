[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsLayerFilterLease-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

[xml]$project = Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) {
    throw 'Mile.Json PackageReference version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'HcsLayerFilterLease.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $nativeInclude 'HcsLayerCatalog.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS layer filter test input not found: $input" }
}

# These are structural assertions only; they do not instantiate the native backend or XAML UI.
$filterManagement = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsLayerFilterManagement.h') -Raw
$layerManagement = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsLayerManagement.h') -Raw
$layerView = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsLayerView.h') -Raw
foreach ($contract in @(
        @{Text=$filterManagement; Pattern='api\.StorageFilter\([^;]+, acquire\)'; Name='filter backend dispatches only from lease intent'},
        @{Text=$layerManagement; Pattern='return ExecuteFilter\(input\)'; Name='management routes filter actions to isolated backend'},
        @{Text=$layerView; Pattern='HcsLayerRecoverStorageFilter'; Name='view exposes recovery action'},
        @{Text=$layerView; Pattern='ExpectedOperationId'; Name='view binds recovery to observed operation nonce'},
        @{Text=$layerView; Pattern='entry\.at\("References"\)\.size\(\)==1'; Name='view restricts recovery to one recorded owner'})) {
    if ($contract.Text -notmatch $contract.Pattern) { throw "Missing storage filter contract: $($contract.Name)" }
    Write-Output "Verified source contract: $($contract.Name)"
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$exe = Join-Path $OutputDirectory 'HcsLayerFilterLease.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsLayerFilterLease.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsLayerFilterLease.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "HCS layer filter lease test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj ole32.lib runtimeobject.lib oleaut32.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS layer filter lease test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS layer filter lease tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-hcs-layer-filter-lease-tests.cmd'
    $quotedIncludes = $includes -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $quotedIncludes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" ole32.lib runtimeobject.lib oleaut32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS layer filter lease build or tests failed: $LASTEXITCODE" }
}
Write-Output "HCS layer filter lease tests passed. Output: $OutputDirectory"
