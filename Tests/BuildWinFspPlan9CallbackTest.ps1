[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [Parameter(Mandatory)][string]$Source,
    [Parameter(Mandatory)][string]$ExecutableName,
    [string]$WinFspSdkDirectory
)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$guestTool = Join-Path $repository 'GuestTool'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$Source = [IO.Path]::GetFullPath($Source)
if ($ExecutableName -notmatch '^[A-Za-z0-9_.-]+\.exe$') { throw 'ExecutableName must be a simple .exe filename.' }
foreach ($value in @($OutputDirectory, $Source, $PSScriptRoot, $guestTool)) {
    if ($value -match '[%!"' + "`r`n" + ']') { throw 'Test build paths contain characters unsafe for an MSVC batch invocation.' }
}
if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) { throw "Test source not found: $Source" }

$winfsp = if ($WinFspSdkDirectory) {
    [IO.Path]::GetFullPath($WinFspSdkDirectory)
} else {
    (Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\WOW6432Node\WinFsp' -Name InstallDir -ErrorAction Stop).InstallDir
}
$inc = Join-Path $winfsp 'inc'
$fuse = Join-Path $inc 'fuse'
$library = Join-Path $winfsp 'lib\winfsp-x64.lib'
foreach ($required in @((Join-Path $fuse 'fuse.h'), $library)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) { throw "WinFsp x64 SDK input is missing: $required" }
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$rpcOutput = Join-Path $OutputDirectory 'rpc-library'
$rpcLibrary = Join-Path $rpcOutput 'NanaBox.GuestFilesystemRpc.lib'
& (Join-Path $guestTool 'BuildGuestFilesystemRpc.ps1') -OutputDirectory $rpcOutput -Architecture x64
if ($LASTEXITCODE -ne 0) { throw "GuestFilesystem RPC library build failed: $LASTEXITCODE" }
if (-not (Test-Path -LiteralPath $rpcLibrary -PathType Leaf)) { throw 'GuestFilesystem RPC library was not produced.' }

$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found: vswhere.exe is unavailable.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'MSVC x64 tools were not found.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'MSVC x64 environment script was not found.' }

$executable = Join-Path $OutputDirectory $ExecutableName
$object = Join-Path $OutputDirectory ($ExecutableName -replace '\.exe$', '.obj')
$batch = Join-Path $OutputDirectory 'build-callback-test.cmd'
$content = @"
@echo off
chcp 65001 >nul
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cd /d "$OutputDirectory"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /O2 /MT /GS /guard:cf /DNANABOX_TEST /I"$rpcOutput" /I"$inc" /I"$fuse" "$Source" /Fo"$object" /Fe:"$executable" /link /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /DEPENDENTLOADFLAG:0x800 "$library" "$rpcLibrary" delayimp.lib /DELAYLOAD:winfsp-x64.dll
if errorlevel 1 exit /b %errorlevel%
"@
[IO.File]::WriteAllText($batch, $content, [Text.UTF8Encoding]::new($false))
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "Native callback test build failed: $LASTEXITCODE" }
Write-Output $executable
