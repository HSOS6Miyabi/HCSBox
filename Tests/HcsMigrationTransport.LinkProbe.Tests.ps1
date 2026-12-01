[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$project = [xml](Get-Content -LiteralPath (Join-Path $nativeInclude 'NanaBox.vcxproj') -Raw)
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) { throw 'Mile.Json package version was not found.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$helpersInclude = Join-Path $packageRoot 'mile.windows.helpers\1.0.1427\Source\Native'
$source = Join-Path $nativeInclude 'HcsMigrationTransport.cpp'
$absolutePath = Join-Path $nativeInclude 'AbsolutePath.cpp'
$probe = Join-Path $PSScriptRoot 'HcsMigrationTransport.LinkProbe.cpp'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
foreach ($input in @((Join-Path $nativeInclude 'HcsMigrationTransport.h'), (Join-Path $nativeInclude 'pch.h'),
        (Join-Path $jsonInclude 'Mile.Json.h'), (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'), $source, $absolutePath, $probe)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS migration transport link-probe input not found: $input" }
}
$sourceObj = Join-Path $OutputDirectory 'HcsMigrationTransport.obj'
$absolutePathObj = Join-Path $OutputDirectory 'AbsolutePath.obj'
$probeObj = Join-Path $OutputDirectory 'HcsMigrationTransport.LinkProbe.obj'
$exe = Join-Path $OutputDirectory 'HcsMigrationTransport.LinkProbe.exe'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$includes = @("/I$nativeInclude", "/I$jsonInclude", "/I$helpersInclude")
$forced = @('/FIwinsock2.h', '/FIpch.h')
if ($clCommand) {
    foreach ($unit in @(@{ Source = $source; Object = $sourceObj }, @{ Source = $probe; Object = $probeObj })) {
        & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- @forced @includes /c $unit.Source "/Fo$($unit.Object)"
        if ($LASTEXITCODE -ne 0) { throw "HCS migration transport compile failed for $($unit.Source): $LASTEXITCODE" }
    }
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- @forced @includes /c $absolutePath "/Fo$absolutePathObj"
    if ($LASTEXITCODE -ne 0) { throw "HCS migration transport dependency compile failed: $LASTEXITCODE" }
    & link.exe /nologo $sourceObj $absolutePathObj $probeObj ole32.lib runtimeobject.lib WindowsApp.lib shell32.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS migration transport minimal link failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-hcs-migration-transport-link-probe.cmd'
    $includeArgs = $includes -join ' '
    $forceArgs = $forced -join ' '
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- $forceArgs $includeArgs /c "$source" /Fo"$sourceObj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- $forceArgs $includeArgs /c "$probe" /Fo"$probeObj"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- $forceArgs $includeArgs /c "$absolutePath" /Fo"$absolutePathObj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$sourceObj" "$absolutePathObj" "$probeObj" ole32.lib runtimeobject.lib WindowsApp.lib shell32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
exit /b 0
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS migration transport compile/link failed: $LASTEXITCODE" }
}
if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Link reported success without producing the probe executable.' }
Write-Output "HCS migration transport compile and link passed. Executable was not run: $exe"
