[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsVmGroupFileAccessRequest-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

[xml]$project = Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode) { throw 'Mile.Json PackageReference version was not found.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$source = Join-Path $PSScriptRoot 'HcsVmGroupFileAccessRequest.Tests.cpp'
$header = Join-Path $repository 'NanaBox\HcsVmGroupFileAccessRequest.h'
$nativeInclude = Join-Path $repository 'NanaBox'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'), $header, $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required pure request test input not found: $input" }
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$exe = Join-Path $OutputDirectory 'HcsVmGroupFileAccessRequest.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsVmGroupFileAccessRequest.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsVmGroupFileAccessRequest.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "Pure request test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Pure request test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Pure request tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-hcs-vm-group-file-access-request-tests.cmd'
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
    if ($LASTEXITCODE -ne 0) { throw "Pure request build or tests failed: $LASTEXITCODE" }
}
Write-Output "HCS VM group file access pure Parse tests passed. Output: $OutputDirectory"
