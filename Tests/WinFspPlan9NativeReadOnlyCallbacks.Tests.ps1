[CmdletBinding()]
param(
    [string]$OutputDirectory = (Join-Path $env:TEMP ("NanaBox-WinFspReadOnlyCallbacks-" + [guid]::NewGuid().ToString('N'))),
    [string]$WinFspSdkDirectory
)

$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$source = Join-Path $PSScriptRoot 'WinFspPlan9NativeReadOnlyCallbacks.Tests.cpp'
$builder = Join-Path $PSScriptRoot 'BuildWinFspPlan9CallbackTest.ps1'
$executableName = 'WinFspPlan9NativeReadOnlyCallbacks.Tests.exe'

$buildArgs = @{
    OutputDirectory = $OutputDirectory
    Source = $source
    ExecutableName = $executableName
}
if ($WinFspSdkDirectory) { $buildArgs.WinFspSdkDirectory = $WinFspSdkDirectory }
$null = & $builder @buildArgs
if ($LASTEXITCODE -ne 0) { throw "Callback fixture build failed: $LASTEXITCODE" }
$executable = Join-Path $OutputDirectory $executableName
$runner = Join-Path $PSScriptRoot 'WinFspPlan9NativeReadOnlyCallbacks.Tests.py'
$pythonLauncher = Get-Command 'py.exe' -ErrorAction SilentlyContinue
if ($pythonLauncher) {
    & $pythonLauncher.Source -3 $runner $executable
} else {
    $python = Get-Command 'python.exe' -ErrorAction Stop
    & $python.Source $runner $executable
}
if ($LASTEXITCODE -ne 0) { throw "Readonly Native callback fixture failed: $LASTEXITCODE" }
