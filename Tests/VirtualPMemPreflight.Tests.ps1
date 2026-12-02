[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [string]$MileJsonIncludeDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-VirtualPMemPreflightTests-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!?"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$projectPath = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
$helperVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Windows.Helpers']/*[local-name()='Version']").InnerText
if ([string]::IsNullOrWhiteSpace($MileJsonIncludeDirectory)) {
    $packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) {
        $env:NUGET_PACKAGES
    } else {
        Join-Path $env:USERPROFILE '.nuget\packages'
    }
    $MileJsonIncludeDirectory = Join-Path $packageRoot "mile.json\$packageVersion\Source\Native"
}
$packageRoot = if (-not [string]::IsNullOrWhiteSpace($env:NUGET_PACKAGES)) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$mileHelpersIncludeDirectory = Join-Path $packageRoot "mile.windows.helpers\$helperVersion\Source\Native"

$nativeIncludeDirectory = Join-Path $repository 'NanaBox'
$testSource = Join-Path $PSScriptRoot 'VirtualPMemPreflight.Tests.cpp'
$parserSource = Join-Path $repository 'NanaBox\AbsolutePath.cpp'
$mileJsonSource = Join-Path $MileJsonIncludeDirectory 'Mile.Json.cpp'
$sdkVersion = '10.0.26100.0'
$sdkRoot = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10'
$cppWinRTIncludeDirectory = Join-Path $sdkRoot "Include\$sdkVersion\cppwinrt"
$sdkIncludeDirectory = Join-Path $sdkRoot "Include\$sdkVersion"
foreach ($path in @(
    $testSource, $parserSource, $mileJsonSource,
    (Join-Path $mileHelpersIncludeDirectory 'Mile.Helpers.CppBase.h'),
    (Join-Path $MileJsonIncludeDirectory 'Mile.Json.h'),
    (Join-Path $cppWinRTIncludeDirectory 'winrt\base.h'),
    (Join-Path $sdkRoot "Lib\$sdkVersion\um\x64\virtdisk.lib")
)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required PMem fixture input not found: $path" }
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$executable = Join-Path $OutputDirectory 'VirtualPMemPreflight.Tests.exe'
$pdb = Join-Path $OutputDirectory 'VirtualPMemPreflight.Tests.pdb'
$sources = @($parserSource, $mileJsonSource, $testSource)
$arguments = @(
    '/nologo', '/std:c++20', '/EHsc', '/W4', '/utf-8', '/DUNICODE', '/D_UNICODE',
    "/I$nativeIncludeDirectory", "/I$MileJsonIncludeDirectory", "/I$mileHelpersIncludeDirectory", "/I$cppWinRTIncludeDirectory", "/I$sdkIncludeDirectory"
) + $sources + @("/Fd$pdb", "/Fe$executable")

if ($clCommand) {
    Push-Location $OutputDirectory
    try {
        & $clCommand.Source @arguments /link virtdisk.lib oleaut32.lib runtimeobject.lib
        if ($LASTEXITCODE -ne 0) { throw "VirtualPMem preflight mock fixture build failed: $LASTEXITCODE" }
        & $executable
        if ($LASTEXITCODE -ne 0) { throw "VirtualPMem preflight mock fixture failed: $LASTEXITCODE" }
    } finally {
        Pop-Location
    }
} else {
    $batch = Join-Path $OutputDirectory 'VirtualPMemPreflight.Tests-build.cmd'
    $includeArgs = '/I"' + $nativeIncludeDirectory + '" /I"' + $MileJsonIncludeDirectory + '" /I"' + $mileHelpersIncludeDirectory + '" /I"' + $cppWinRTIncludeDirectory + '" /I"' + $sdkIncludeDirectory + '"'
    $sourceArgs = ($sources | ForEach-Object { '"' + $_ + '"' }) -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE $includeArgs $sourceArgs /Fd"$pdb" /Fe"$executable" /link virtdisk.lib oleaut32.lib runtimeobject.lib
if errorlevel 1 exit /b %errorlevel%
"$executable"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "VirtualPMem preflight mock fixture build or checks failed: $LASTEXITCODE" }
}

Write-Output "VirtualPMem preflight production-helper mock tests passed. Output: $OutputDirectory"
