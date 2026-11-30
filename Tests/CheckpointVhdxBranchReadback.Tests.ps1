[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory, [switch]$CompileOnly)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
$project = [xml](Get-Content -LiteralPath $projectPath -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
$helperVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $jsonVersionNode -or -not $helperVersionNode) { throw 'Required NanaBox native package versions were not found.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$includeDirs = @(
    (Join-Path $repository 'NanaBox'),
    (Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))),
    (Join-Path $nugetRoot (Join-Path 'mile.windows.helpers' (Join-Path $helperVersionNode.InnerText 'Source\Native')))
)
$sources = @(
    (Join-Path $PSScriptRoot 'CheckpointVhdxBranchReadbackTests.cpp'),
    (Join-Path $repository 'NanaBox\CheckpointDisk.cpp'),
    (Join-Path $repository 'NanaBox\AbsolutePath.cpp')
)
foreach ($sourcePath in (@($sources) + @((Join-Path $includeDirs[0] 'CheckpointDiskConsolidation.h'), (Join-Path $includeDirs[0] 'pch.h')))) {
    if (-not (Test-Path -LiteralPath $sourcePath -PathType Leaf)) { throw "Required VHDX branch test input not found: $sourcePath" }
}
foreach ($include in $includeDirs) { if (-not (Test-Path -LiteralPath $include -PathType Container)) { throw "Required include directory not found: $include" } }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe = Join-Path $OutputDirectory 'CheckpointVhdxBranchReadbackTests.exe'
$includeArgs = ($includeDirs | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$sourceArgs = ($sources | ForEach-Object { '"' + $_ + '"' }) -join ' '
$batch = Join-Path $OutputDirectory 'build-checkpoint-vhdx-branch-readback-tests.cmd'
$runLines = if ($CompileOnly) { '@echo Build-only mode; test executable not run.' } else {
    @('"' + $exe + '" "' + $OutputDirectory + '\NanaBox-CheckpointVhdxBranch-' + [guid]::NewGuid().ToString('N') + '"', 'exit /b %errorlevel%') -join "`r`n"
}
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /Y- $includeArgs $sourceArgs /Fo:"$OutputDirectory\\" /Fe:"$exe" /link virtdisk.lib runtimeobject.lib windowsapp.lib advapi32.lib ole32.lib oleaut32.lib bcrypt.lib uuid.lib
if errorlevel 1 exit /b %errorlevel%
$runLines
"@ | Set-Content -LiteralPath $batch -Encoding ascii
Push-Location -LiteralPath $OutputDirectory
try { & $env:ComSpec /d /c $batch }
finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw "Checkpoint VHDX branch readback integration test failed: $LASTEXITCODE" }
if ($CompileOnly) { Write-Output "Checkpoint VHDX branch readback integration executable built: $exe" }
else { Write-Output "Checkpoint VHDX branch readback integration test passed. Output: $OutputDirectory" }
