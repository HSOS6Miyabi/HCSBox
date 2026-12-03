[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory,
    [string]$MileHelpersIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeIncludeDirectory 'NanaBox.vcxproj'
$source = Join-Path $PSScriptRoot 'ContainerTypedOptionsComposition.Tests.cpp'
foreach ($path in @(
    $projectPath,
    $source,
    (Join-Path $nativeIncludeDirectory 'HcsContainerTypedOptions.h'),
    (Join-Path $nativeIncludeDirectory 'HcsContainerMappedResources.h'),
    (Join-Path $nativeIncludeDirectory 'HcsContainerRegistryDevices.h')
)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required production typed-options test input was not found: $path"
    }
}

[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
    $env:NUGET_PACKAGES
} else {
    Join-Path $env:USERPROFILE '.nuget\packages'
}
$jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
$helpersVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']")
if (-not $jsonVersion -or [string]::IsNullOrWhiteSpace($jsonVersion.InnerText)) { throw 'Mile.Json package version was not found in NanaBox.vcxproj.' }
if (-not $helpersVersion -or [string]::IsNullOrWhiteSpace($helpersVersion.InnerText)) { throw 'Mile.Windows.Helpers package version was not found in NanaBox.vcxproj.' }
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $MileJsonIncludeDirectory = Join-Path $packageRoot "mile.json\$($jsonVersion.InnerText)\Source\Native"
}
if ([string]::IsNullOrWhiteSpace($MileHelpersIncludeDirectory)) {
    $MileHelpersIncludeDirectory = Join-Path $packageRoot "mile.windows.helpers\$($helpersVersion.InnerText)\Source\Native"
}
foreach ($path in @((Join-Path $MileJsonIncludeDirectory 'Mile.Json.h'),
        (Join-Path $MileHelpersIncludeDirectory 'Mile.Helpers.CppBase.h'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Project-locked native include is unavailable: $path" }
}

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-ContainerTypedOptionsComposition-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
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

$executable = Join-Path $OutputDirectory 'ContainerTypedOptionsComposition.Tests.exe'
$pdb = Join-Path $OutputDirectory 'ContainerTypedOptionsComposition.Tests.pdb'
$arguments = @(
    '/nologo', '/std:c++20', '/EHsc', '/W4', '/WX', '/wd4456', '/utf-8', '/DUNICODE', '/D_UNICODE', '/DNOMINMAX',
    '/FIWindows.h', '/FIobjbase.h', "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory",
    "/I$MileHelpersIncludeDirectory", $source, "/Fd$pdb", "/Fe$executable",
    '/link', 'ole32.lib', 'oleaut32.lib', 'runtimeobject.lib'
)

if ($compiler) {
    Push-Location $OutputDirectory
    try {
        & $compiler.Source @arguments
        if ($LASTEXITCODE -ne 0) { throw "Typed-options composition compile failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "Typed-options composition checks failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    $batch = Join-Path $OutputDirectory 'ContainerTypedOptionsComposition.Tests-build.cmd'
    $includeArgs = '/FIWindows.h /FIobjbase.h /DNOMINMAX /I"' + $nativeIncludeDirectory + '" /I"' + $MileJsonIncludeDirectory + '" /I"' + $MileHelpersIncludeDirectory + '"'
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /wd4456 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX $includeArgs "$source" /Fd"$pdb" /Fe"$executable" /link ole32.lib oleaut32.lib runtimeobject.lib
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Typed-options composition compile or execution failed: $LASTEXITCODE" }
}

Write-Output "Production typed-options composition fixture passed. Output: $OutputDirectory"
