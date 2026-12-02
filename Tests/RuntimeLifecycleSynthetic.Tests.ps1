[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$source = Join-Path $PSScriptRoot 'RuntimeLifecycleSynthetic.Tests.cpp'
$serviceSource = Join-Path $repository 'NanaBox\RuntimeService.cpp'
$runtimeSource = Join-Path $repository 'NanaBox\VirtualMachineRuntime.cpp'
foreach ($path in @($source,$serviceSource,$runtimeSource)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required lifecycle test input not found: $path" }
}

# Bind the fake decision table to the production branches that it models. These
# are structural checks; native SCM, HCS and process waits remain un-injected.
$service = Get-Content -LiteralPath $serviceSource -Raw
$runtime = Get-Content -LiteralPath $runtimeSource -Raw
$startIfRunningPattern = 'Start\s*==\s*"Start"\s*\|\|\s*\(\s*Start\s*==\s*"StartIfRunning"\s*&&\s*(?:Vm|Profile)\.value\("WasRunning",\s*false\)\s*\)'
$startMatches = [regex]::Matches($service,$startIfRunningPattern)
if ($startMatches.Count -lt 2) { throw 'RuntimeService startup/reconnect paths no longer bind StartIfRunning to WasRunning.' }

$stopStart = $service.IndexOf('bool Stop(Worker const& Vm', [StringComparison]::Ordinal)
$stopEnd = $service.IndexOf('#include "RuntimeServiceRefresh.inl"', $stopStart, [StringComparison]::Ordinal)
if ($stopStart -lt 0 -or $stopEnd -le $stopStart) { throw 'Could not isolate the production Stop implementation.' }
$stop = $service.Substring($stopStart,$stopEnd-$stopStart)
foreach ($required in @(
    'Policy.at("StopTimeoutSeconds")',
    'Control(Vm, Command, Remaining)',
    'WaitForSingleObject(Vm.Process.get()',
    'Policy.at("ForceOnTimeout")',
    'TerminateProcess(Vm.Process.get(), ERROR_TIMEOUT)',
    'WaitForSingleObject(Vm.Process.get(), 30000) == WAIT_OBJECT_0'
)) { if (-not $stop.Contains($required)) { throw "Production Stop implementation is missing expected behavior: $required" } }
if (-not $service.Contains('The virtual machine did not stop within its configured timeout.') -or
    -not $service.Contains('The runtime was retained after the stop timeout.')) {
    throw 'RuntimeService no longer records a stop timeout/retained-owner failure.'
}

$pendingText = 'NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation").is_null()'
$pendingAt = $runtime.IndexOf($pendingText,[StringComparison]::Ordinal)
$hcsAt = $runtime.IndexOf('OpenScopedHcsSystem(this->m_Configuration.HcsIdentity', $pendingAt, [StringComparison]::Ordinal)
if ($pendingAt -lt 0 -or $hcsAt -le $pendingAt -or
    -not $runtime.Contains('Recover the pending native checkpoint transaction before starting the virtual machine.')) {
    throw 'Cold-start guard no longer rejects a pending checkpoint transaction before opening HCS.'
}

$exe = Join-Path $OutputDirectory 'RuntimeLifecycleSynthetic.Tests.exe'
$obj = Join-Path $OutputDirectory 'RuntimeLifecycleSynthetic.Tests.obj'
$include = Join-Path $repository 'NanaBox'
$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /c $source "/Fo$obj"
    if ($LASTEXITCODE -ne 0) { throw "Lifecycle synthetic test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "Lifecycle synthetic test link failed: $LASTEXITCODE" }
} else {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
    $batch = Join-Path $OutputDirectory 'build-runtime-lifecycle-synthetic-tests.cmd'
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++17 /EHsc /W4 /WX /utf-8 /c "$source" /Fo"$obj"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "Lifecycle synthetic tests failed: $LASTEXITCODE" }
}
if ($clCommand) {
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Lifecycle synthetic tests failed: $LASTEXITCODE" }
}
Write-Output "Runtime lifecycle synthetic checks and production source guards passed. Output: $OutputDirectory"
