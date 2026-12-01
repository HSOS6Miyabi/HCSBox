[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
[xml]$project=Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$nugetRoot=if($env:NUGET_PACKAGES){$env:NUGET_PACKAGES}else{Join-Path $env:USERPROFILE '.nuget\packages'}
function IncludeDir([string]$package,[string]$sentinel){
    $version=$project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='$package']/*[local-name()='Version']")
    if(-not $version){throw "Package version missing: $package"}
    $path=Join-Path $nugetRoot (Join-Path $package.ToLowerInvariant() (Join-Path $version.InnerText 'Source\Native'))
    if(-not(Test-Path -LiteralPath (Join-Path $path $sentinel))){throw "Package include missing: $path"}
    $path
}
$runtime=Join-Path $repository 'NanaBox'
$includes=@($runtime,(IncludeDir 'Mile.Json' 'Mile.Json.h'),(IncludeDir 'Mile.Windows.Helpers' 'Mile.Helpers.CppBase.h'))
$source=Join-Path $PSScriptRoot 'CheckpointArtifactMaintenance.Tests.cpp'
foreach($file in @($source,(Join-Path $runtime 'CheckpointArtifactMaintenance.h'),(Join-Path $runtime 'pch.h'))){if(-not(Test-Path -LiteralPath $file -PathType Leaf)){throw "Required input missing: $file"}}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if(-not(Test-Path -LiteralPath $vswhere)){throw 'MSVC was not found; vswhere.exe is unavailable.'}
$vcvars=& $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat'|Select-Object -First 1
if(-not $vcvars -or -not(Test-Path -LiteralPath $vcvars)){throw 'No Visual Studio x64 C++ toolchain was found.'}
$exe=Join-Path $OutputDirectory 'CheckpointArtifactMaintenance.Tests.exe'
$includeArgs=($includes|ForEach-Object{'/I"'+$_+'"'}) -join ' '
$batch=Join-Path $OutputDirectory 'build-checkpoint-artifact-maintenance-tests.cmd'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /Y- $includeArgs "$source" /Fe:"$exe" /link virtdisk.lib runtimeobject.lib windowsapp.lib advapi32.lib ole32.lib oleaut32.lib bcrypt.lib uuid.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
Push-Location -LiteralPath $OutputDirectory
try{& $env:ComSpec /d /c $batch}finally{Pop-Location}
if($LASTEXITCODE -ne 0){throw "Checkpoint artifact maintenance tests failed: $LASTEXITCODE"}
Write-Output "Checkpoint artifact maintenance tests passed. Output: $OutputDirectory"
