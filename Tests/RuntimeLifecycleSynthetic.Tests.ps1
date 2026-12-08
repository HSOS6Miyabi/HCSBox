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

$stopStart = $service.IndexOf('bool Stop(Catalog const& Store, Worker& Vm,', [StringComparison]::Ordinal)
if ($stopStart -lt 0) { throw 'Could not locate the production Stop implementation.' }
$stopEnd = $service.IndexOf('#include "RuntimeServiceRefresh.inl"', $stopStart, [StringComparison]::Ordinal)
if ($stopEnd -le $stopStart) { throw 'Could not locate the end of the production Stop implementation.' }
$stop = $service.Substring($stopStart,$stopEnd-$stopStart)
$previous = -1
foreach ($required in @(
    'Policy.at("StopTimeoutSeconds")',
    'Control(Vm, Command, Remaining, &Vm.LastOwnerStatus)',
    'WaitForSingleObject(Vm.Process.get(), Now >= Deadline ? 0 : static_cast<DWORD>(Deadline - Now)) == WAIT_OBJECT_0',
    'Vm.Profile.contains("ForcedStopTarget") || Action == "TurnOff" || Policy.at("ForceOnTimeout").get<bool>()',
    'auto Grace = ::GetTickCount64() + 30000',
    'TerminateWorkerHcs(Store, Vm, Grace)',
    'ObserveForcedTermination(Vm, Grace)',
    'WaitForSingleObject(Vm.Process.get(), After < Grace ? static_cast<DWORD>(Grace - After) : 0)',
    'if (!Vm.HcsTerminationConfirmed)',
    'TerminateProcess(Vm.Process.get(), 0)',
    'WaitForSingleObject(Vm.Process.get(), 5000)',
    'if (Wait != WAIT_OBJECT_0)',
    'return ConfirmForcedWorkerExit(Store, Vm)',
    'Forced stop is unconfirmed (HRESULT ',
    'Entry["LastError"] = Message',
    'return false;'
)) {
    $position = $stop.IndexOf($required, $previous + 1, [StringComparison]::Ordinal)
    if ($position -lt 0) { throw "Production Stop implementation is missing expected behavior or order: $required" }
    $previous = $position
}
if (-not $service.Contains('The virtual machine did not stop within its configured timeout.') -or
    -not $service.Contains('if (Found != Workers.end() && !Stop(State.Store, Found->second, 0, &ControlFailure))') -or
    -not $service.Contains('if (!ControlFailure.empty()) Vm["LastError"] = ControlFailure;')) {
    throw 'RuntimeService no longer records a stop timeout or preserves a specific stop failure.'
}

$pendingAssignment = 'auto pendingCheckpoint=NanaBox::NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation");'
$retainedMarker = 'bool retainedContinuation=Reason==RuntimeStartReason::CheckpointContinuation&&'
$pendingGuard = 'if (!pendingCheckpoint.is_null()&&!retainedContinuation)'
$pendingAt = $runtime.IndexOf($pendingAssignment,[StringComparison]::Ordinal)
if ($pendingAt -lt 0) { throw 'Could not locate the production pending-checkpoint observation.' }
$retainedAt = $runtime.IndexOf($retainedMarker,$pendingAt,[StringComparison]::Ordinal)
if ($retainedAt -lt 0) { throw 'Could not locate the production retained-continuation exception.' }
$guardAt = $runtime.IndexOf($pendingGuard,$retainedAt,[StringComparison]::Ordinal)
if ($guardAt -lt 0) { throw 'Could not locate the production ordinary pending-checkpoint rejection.' }
$hcsAt = $runtime.IndexOf('OpenScopedHcsSystem(this->m_Configuration.HcsIdentity', $guardAt, [StringComparison]::Ordinal)
if ($hcsAt -lt 0 -or $pendingAt -ge $retainedAt -or $retainedAt -ge $guardAt -or $guardAt -ge $hcsAt) {
    throw 'Pending-checkpoint observation, continuation exception, rejection and HCS open are out of order.'
}
$continuation = $runtime.Substring($retainedAt,$guardAt-$retainedAt)
foreach ($required in @(
    'm_PendingProductionState&&m_PendingProductionState->Recovery',
    'm_PendingProductionState->Recovery->SourceReleased&&!m_PendingProductionState->Recovery->Continued',
    '!pendingCheckpoint.is_null()&&pendingCheckpoint.at("Id")==m_PendingProductionState->Recovery->Journal->Id()',
    'pendingCheckpoint.at("Phase")=="ContinuationAwaitingThaw"',
    'pendingCheckpoint.at("Payload").at("AuthorizedContinuationContent")==ConfigurationFileContent',
    'm_PendingProductionState->Recovery->ContinuationContent==ConfigurationFileContent'
)) { if (-not $continuation.Contains($required)) { throw "Retained continuation exception is missing its binding: $required" } }
if (-not $runtime.Contains('Recover the pending native checkpoint transaction before starting the virtual machine.')) {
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
