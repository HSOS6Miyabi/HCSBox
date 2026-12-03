[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeIncludeDirectory 'NanaBox.vcxproj'
$source = Join-Path $PSScriptRoot 'HcsHostedSystem.Tests.cpp'

foreach ($path in @(
    $projectPath,
    $source,
    (Join-Path $nativeIncludeDirectory 'HcsHostedContainerWorkflow.h'),
    (Join-Path $nativeIncludeDirectory 'HcsContainerConfiguration.h'),
    (Join-Path $nativeIncludeDirectory 'HcsContainerScope.h'),
    (Join-Path $nativeIncludeDirectory 'HcsHostedSystemDependencies.h')
)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required HostedSystem pure-test input was not found: $path"
    }
}

[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $packageVersionNode -or [string]::IsNullOrWhiteSpace($packageVersionNode.InnerText)) {
    throw 'Mile.Json package version was not found in NanaBox.vcxproj.'
}
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
        $env:NUGET_PACKAGES
    } else {
        Join-Path $env:USERPROFILE '.nuget\packages'
    }
    $MileJsonIncludeDirectory = Join-Path $packageRoot "mile.json\$($packageVersionNode.InnerText)\Source\Native"
}
if (-not (Test-Path -LiteralPath (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h') -PathType Leaf)) {
    throw "The project-locked Mile.Json native headers are unavailable: $MileJsonIncludeDirectory"
}
$helpersVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $helpersVersionNode -or [string]::IsNullOrWhiteSpace($helpersVersionNode.InnerText)) {
    throw 'Mile.Windows.Helpers package version was not found in NanaBox.vcxproj.'
}
$packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
    $env:NUGET_PACKAGES
} else {
    Join-Path $env:USERPROFILE '.nuget\packages'
}
$helpersIncludeDirectory = Join-Path $packageRoot "mile.windows.helpers\$($helpersVersionNode.InnerText)\Source\Native"
if (-not (Test-Path -LiteralPath (Join-Path $helpersIncludeDirectory 'Mile.Helpers.CppBase.h') -PathType Leaf)) {
    throw "The project-locked Mile.Windows.Helpers native headers are unavailable: $helpersIncludeDirectory"
}

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-HcsHostedSystem-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$compiler = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $compiler) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'HcsHostedSystem.Tests.exe'
$pdb = Join-Path $OutputDirectory 'HcsHostedSystem.Tests.pdb'
$arguments = @(
    '/nologo', '/std:c++20', '/EHsc', '/W4', '/WX', '/utf-8', '/DUNICODE', '/D_UNICODE',
    '/FIWindows.h', '/FIobjbase.h',
    "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory", "/I$helpersIncludeDirectory",
    $source, "/Fd$pdb", "/Fe$executable", '/link', 'ole32.lib', 'oleaut32.lib', 'runtimeobject.lib'
)

if ($compiler) {
    Push-Location $OutputDirectory
    try {
        & $compiler.Source @arguments
        if ($LASTEXITCODE -ne 0) { throw "HostedSystem focused fixture compile failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "HostedSystem focused fixture failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    $batch = Join-Path $OutputDirectory 'HcsHostedSystem.Tests-build.cmd'
    $includeArgs = '/FIWindows.h /FIobjbase.h /I"' + $nativeIncludeDirectory + '" /I"' + $MileJsonIncludeDirectory + '" /I"' + $helpersIncludeDirectory + '"'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $includeArgs "$source" /Fd"$pdb" /Fe"$executable" /link ole32.lib oleaut32.lib runtimeobject.lib
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HostedSystem focused fixture compile or execution failed: $LASTEXITCODE" }
}

Write-Output "HostedSystem focused pure fixture passed. Output: $OutputDirectory"
