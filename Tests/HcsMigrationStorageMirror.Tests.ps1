[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)

$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$projectPath=Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project=Get-Content -LiteralPath $projectPath -Raw
function PackageInclude([string]$name,[string]$relative,[string]$sentinel) {
    $node=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='$name']/*[local-name()='Version']")
    if (-not $node -or [string]::IsNullOrWhiteSpace($node.InnerText)) { throw "Package version missing: $name" }
    $root=if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
    $include=Join-Path $root (Join-Path $name.ToLowerInvariant() (Join-Path $node.InnerText $relative))
    if (-not (Test-Path -LiteralPath (Join-Path $include $sentinel) -PathType Leaf)) { throw "Package include missing: $include" }
    return $include
}
$runtimeInclude=Join-Path $repository 'NanaBox'
$jsonInclude=PackageInclude 'Mile.Json' 'Source\Native' 'Mile.Json.h'
$helpersInclude=PackageInclude 'Mile.Windows.Helpers' 'Source\Native' 'Mile.Helpers.CppBase.h'
$source=Join-Path $PSScriptRoot 'HcsMigrationStorageMirror.Tests.cpp'
$header=Join-Path $runtimeInclude 'HcsMigrationStorageMirror.h'
$utils=Join-Path $runtimeInclude 'Utils.h'
foreach ($path in @($source,$header,$utils,(Join-Path $runtimeInclude 'pch.h'))) { if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required input missing: $path" } }
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe=Join-Path $OutputDirectory 'HcsMigrationStorageMirror.Tests.exe'
$obj=Join-Path $OutputDirectory 'HcsMigrationStorageMirror.Tests.obj'
$includeArgs='/I"' + $runtimeInclude + '" /I"' + $jsonInclude + '" /I"' + $helpersInclude + '"'
$batch=Join-Path $OutputDirectory 'build-hcs-migration-storage-mirror-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /Y- $includeArgs /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" windowsapp.lib runtimeobject.lib virtdisk.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "HCS storage mirror fake tests failed: $LASTEXITCODE" }
Write-Output "HCS storage mirror fake tests passed. Output: $OutputDirectory"
$groupSource=Join-Path $PSScriptRoot 'HcsMigrationStorageGroup.Tests.cpp'
$groupExe=Join-Path $OutputDirectory 'HcsMigrationStorageGroup.Tests.exe'
$groupObj=Join-Path $OutputDirectory 'HcsMigrationStorageGroup.Tests.obj'
$groupBatch=Join-Path $OutputDirectory 'build-hcs-migration-storage-group-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /Y- $includeArgs /c "$groupSource" /Fo"$groupObj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$groupObj" windowsapp.lib runtimeobject.lib virtdisk.lib ole32.lib /OUT:"$groupExe"
if errorlevel 1 exit /b %errorlevel%
"$groupExe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $groupBatch -Encoding ascii
& $env:ComSpec /d /c $groupBatch
if ($LASTEXITCODE -ne 0) { throw "HCS storage group tests failed: $LASTEXITCODE" }
Write-Output "HCS storage group tests passed. Output: $OutputDirectory"
