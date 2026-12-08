#requires -Version 7.0
[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$scriptPath = Join-Path $PSScriptRoot 'GuestFilesystemProviderReconnect.Tests.py'
$python = Get-Command python.exe -ErrorAction Stop
$arguments = @($scriptPath)
if ($OutputDirectory) { $arguments += @('--output-directory', [IO.Path]::GetFullPath($OutputDirectory)) }

# Use an already configured compiler environment when available. GitHub's
# setup-msbuild action does not necessarily add cl.exe to the PowerShell PATH.
$cl = Get-Command cl.exe -ErrorAction SilentlyContinue
$gnu = Get-Command g++.exe -ErrorAction SilentlyContinue
if ($cl -or $gnu) {
    & $python.Source @arguments
    if ($LASTEXITCODE -ne 0) { throw "Provider reconnect mock fixture failed: $LASTEXITCODE" }
    return
}

$programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
$vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'The x64 C++ toolchain was not found.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'The x64 Visual Studio environment script was not found.' }

$values = @($vcvars, $python.Source, $scriptPath)
if ($OutputDirectory) { $values += [IO.Path]::GetFullPath($OutputDirectory) }
foreach ($value in $values) {
    if ($value -match '[%!"&\r\n]') { throw 'Compiler wrapper paths contain characters unsafe for cmd.exe.' }
}
$pythonArgs = '"{0}" "{1}"' -f $python.Source, $scriptPath
if ($OutputDirectory) { $pythonArgs += ' --output-directory "{0}"' -f [IO.Path]::GetFullPath($OutputDirectory) }
$command = 'call "{0}" >nul && {1}' -f $vcvars, $pythonArgs
& $env:ComSpec /d /s /c $command
if ($LASTEXITCODE -ne 0) { throw "Provider reconnect mock fixture failed: $LASTEXITCODE" }
