[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-NetworkReconciliation-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) {
    throw 'Mile.Json PackageReference version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'NetworkReconciliation.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $nativeInclude 'NetworkReconciliation.h'),
        (Join-Path $nativeInclude 'NetworkDeviceAdmission.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required network reconciliation test input not found: $input" }
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$exe = Join-Path $OutputDirectory 'NetworkReconciliation.Tests.exe'
$obj = Join-Path $OutputDirectory 'NetworkReconciliation.Tests.obj'
$pdb = Join-Path $OutputDirectory 'NetworkReconciliation.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "Network reconciliation test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Network reconciliation test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Network reconciliation tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-network-reconciliation-tests.cmd'
    $quotedIncludes = $includes -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $quotedIncludes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Network reconciliation build or tests failed: $LASTEXITCODE" }
}
Write-Output "Network reconciliation tests passed. Output: $OutputDirectory"
