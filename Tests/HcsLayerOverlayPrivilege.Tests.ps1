[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsLayerOverlayPrivilege-' + [guid]::NewGuid().ToString('N'))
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
$source = Join-Path $PSScriptRoot 'HcsLayerOverlayPrivilege.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'),
        (Join-Path $nativeInclude 'HcsLayerOverlayDisk.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS overlay privilege test input not found: $input" }
}

# Constructor/restore failure injection is unavailable; these assertions pin the exact native-call ordering.
$privilegeHeader = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsLayerOverlayDisk.h') -Raw
foreach ($contract in @(
        @{Pattern='OpenThreadToken\([\s\S]*?ERROR_NO_TOKEN'; Name='existing impersonation is captured before fallback'},
        @{Pattern='if \(!Previous\)[\s\S]*?OpenProcessToken'; Name='process token is used only when no thread token exists'},
        @{Pattern='Previous \? Previous\.get\(\) : process\.get\(\)'; Name='existing impersonation is duplicated, not replaced by process identity'},
        @{Pattern='SetLastError\(ERROR_SUCCESS\)[\s\S]*?AdjustTokenPrivileges[\s\S]*?GetLastError\(\)[\s\S]*?ERROR_SUCCESS'; Name='NOT_ALL_ASSIGNED is treated as failure'},
        @{Pattern='SetThreadToken\(nullptr, Effective\.get\(\)\)\); Installed = true'; Name='effective token is installed only after successful privilege assignment'},
        @{Pattern='Installed && !::SetThreadToken\(nullptr, Previous \? Previous\.get\(\) : nullptr\).*?std::terminate'; Name='destructor restores exact prior token or terminates'})) {
    if ($privilegeHeader -notmatch $contract.Pattern) { throw "Missing overlay token contract: $($contract.Name)" }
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

$exe = Join-Path $OutputDirectory 'HcsLayerOverlayPrivilege.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsLayerOverlayPrivilege.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsLayerOverlayPrivilege.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude", "/I$helpersInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay privilege test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj virtdisk.lib advapi32.lib ole32.lib runtimeobject.lib oleaut32.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay privilege test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay privilege test failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-hcs-layer-overlay-privilege-tests.cmd'
    $quotedIncludes = $includes -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $quotedIncludes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" virtdisk.lib advapi32.lib ole32.lib runtimeobject.lib oleaut32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS overlay privilege build or test failed: $LASTEXITCODE" }
}
Write-Output "HCS overlay privilege test passed. Output: $OutputDirectory"
