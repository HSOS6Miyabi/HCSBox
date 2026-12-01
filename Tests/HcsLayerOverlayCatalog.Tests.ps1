[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsLayerOverlayCatalog-' + [guid]::NewGuid().ToString('N'))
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
$helpersInclude = Join-Path $packageRoot 'mile.windows.helpers\1.0.1427\Source\Native'
$nativeInclude = Join-Path $repository 'NanaBox'
$source = Join-Path $PSScriptRoot 'HcsLayerOverlayCatalog.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'),
        (Join-Path $nativeInclude 'HcsLayerOverlayCatalog.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS overlay catalog test input not found: $input" }
}

# Source assertions are review aids; runtime behavior of the native executor is not simulated here.
$management = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsLayerOverlayManagement.h') -Raw
foreach ($contract in @(
        @{Pattern='revision != Unsigned\(overlays\.Snapshot\(\)\.at\("Revision"\)\)'; Name='requests require current overlay revision'},
        @{Pattern='ExpectedOperationId'; Name='recovery checks observed operation nonce'},
        @{Pattern='item\.at\("OperationId"\) != expected'; Name='recovery compares exact operation nonce'},
        @{Pattern='owners\.size\(\) != 1 \|\| owner == owners\.end\(\)'; Name='recovery is restricted to the sole remaining owner'},
        @{Pattern='catch \(\.\.\.\)[\s\S]*?item\["Phase"\] = "Uncertain"'; Name='failed executor operation remains uncertain'},
        @{Pattern='No fallback detach, recursive delete, retry or release of owners'; Name='failure path preserves owner and disk state'})) {
    if ($management -notmatch $contract.Pattern) { throw "Missing overlay executor contract: $($contract.Name)" }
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

$exe = Join-Path $OutputDirectory 'HcsLayerOverlayCatalog.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsLayerOverlayCatalog.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsLayerOverlayCatalog.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude", "/I$helpersInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay catalog test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj ole32.lib runtimeobject.lib oleaut32.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay catalog test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay catalog tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-hcs-layer-overlay-catalog-tests.cmd'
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
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay catalog build or tests failed: $LASTEXITCODE" }
}
Write-Output "HCS overlay catalog tests passed. Output: $OutputDirectory"
