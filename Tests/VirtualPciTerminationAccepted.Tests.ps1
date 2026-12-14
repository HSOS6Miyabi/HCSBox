#Requires -Version 7.0
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$RepositoryRoot = Split-Path -Parent $PSScriptRoot
$RepositoryRoot = [IO.Path]::GetFullPath($RepositoryRoot)
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$repoNative = Join-Path $RepositoryRoot 'NanaBox'
$fixture = Join-Path $PSScriptRoot 'VirtualPciTerminationAccepted.Tests.cpp'
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$checks = 0
function Assert-Check([bool]$Condition, [string]$Message) {
    $script:checks++
    if (-not $Condition) { throw "FAIL source contract $($script:checks): $Message" }
}
function Read-Source([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Missing source: $Path" }
    [IO.File]::ReadAllText($Path)
}
function Slice-Between([string]$Text, [string]$Start, [string]$End) {
    $i = $Text.IndexOf($Start, [StringComparison]::Ordinal)
    if ($i -lt 0) { throw "Source anchor not found: $Start" }
    $j = $Text.IndexOf($End, $i + $Start.Length, [StringComparison]::Ordinal)
    if ($j -lt 0) { throw "Source end anchor not found: $End" }
    $Text.Substring($i, $j - $i)
}
function Assert-Order([string]$Text, [string[]]$Needles, [string]$Message) {
    $previous = -1
    foreach ($needle in $Needles) {
        $at = $Text.IndexOf($needle, [StringComparison]::Ordinal)
        if ($at -lt 0 -or $at -le $previous) { Assert-Check $false $Message; return }
        $previous = $at
    }
    Assert-Check $true $Message
}


$runtime = Read-Source (Join-Path $repoNative 'VirtualMachineRuntime.cpp')
$runtimeHeader = Read-Source (Join-Path $repoNative 'VirtualMachineRuntime.h')
$pciRuntime = Read-Source (Join-Path $repoNative 'VirtualMachineRuntime.VirtualPci.cpp')
$forceHeader = Read-Source (Join-Path $repoNative 'VirtualPciForcePower.h')
$hostCompute = Read-Source (Join-Path $repoNative 'HostCompute.cpp')

$epochAccepted = Slice-Between $runtimeHeader 'bool HasAcceptedTerminationForCurrentEpoch()' 'bool HasObservedCurrentEpochExit()'
Assert-Check ($epochAccepted.Contains('m_TerminationAccepted') -and $epochAccepted.Contains('m_TerminationGeneration==m_VirtualMachineGeneration') -and $epochAccepted.Contains('m_TerminationRuntimeId==m_VirtualMachineGuid')) 'accepted proof must be bound to the current runtime id and generation'
$exitObserved = Slice-Between $runtimeHeader 'bool HasObservedCurrentEpochExit()' 'void PrepareOwnedTerminationProof()'
Assert-Check ($exitObserved.Contains('m_VirtualMachineGeneration && m_ExitedRuntimeGeneration==m_VirtualMachineGeneration && !m_VirtualMachineRunning')) 'exit proof must be a nonzero matching generation with the owner stopped'
$inspectProjection = Slice-Between $pciRuntime 'auto inspectResult=' 'if(action=="Inspect"&&HasObservedCurrentEpochExit())'
Assert-Check ($inspectProjection.Contains('TerminationAcceptedForEpoch') -and $inspectProjection.Contains('EpochExitProven')) 'Inspect must expose acceptance and exact exit proof to recovery UI'
$waitUnknownRecovery = Slice-Between $pciRuntime 'catch(winrt::hresult_error const& error)' '    if(m_HcsTemplateTransition'
Assert-Check ($waitUnknownRecovery.Contains('!forceAttempted||!HasAcceptedTerminationForCurrentEpoch()') -and $waitUnknownRecovery.Contains('"RetireFence",false') -and $waitUnknownRecovery.Contains('Await its exit; do not submit Terminate again.')) 'accepted wait-unknown response must retain the fence and direct callers to await exit'
$nativeTerminate = Slice-Between $hostCompute 'void NanaBox::ComputeSystem::Terminate(std::function<void()> Accepted)' 'void NanaBox::ComputeSystem::Pause('
Assert-Order $nativeTerminate @('winrt::check_hresult(::HcsTerminateComputeSystem(', 'if(Accepted)Accepted();', '::WaitForOperationResult(') 'accepted callback must follow successful HCS submission and precede wait'

$forceBody = Slice-Between $runtime 'void NanaBox::VirtualMachineRuntime::ForcePowerOff()' 'bool NanaBox::VirtualMachineRuntime::AcceptExit('
Assert-Order $forceBody @('if(HasAcceptedTerminationForCurrentEpoch())return;', 'PrepareOwnedTerminationProof();', 'this->m_VirtualMachine->Terminate([this,generation]() noexcept {ObserveOwnedTerminationAccepted(generation);});') 'force path must skip only accepted same-epoch proof and observe native acceptance before wait'
Assert-Check (-not $forceBody.Contains('m_PowerTransitionPending')) 'generic power fence must not suppress force submission'

$helperBody = Slice-Between $forceHeader 'RequestEpochForcePowerOff(' '    {'
$helperSignature = $helperBody
Assert-Check ($helperSignature.Contains('bool terminationAcceptedForEpoch') -and -not $helperSignature.Contains('pending')) 'force helper signature must take epoch acceptance, not generic pending state'
$forceCall = Slice-Between $pciRuntime 'RequestEpochForcePowerOff(request' ');'
Assert-Check ($forceHeader.Contains('if(running&&!terminationAcceptedForEpoch)force();')) 'only an unaccepted running epoch may invoke the force callback'
Assert-Check ($forceCall.Contains('HasAcceptedTerminationForCurrentEpoch()') -and -not $forceCall.Contains('m_PowerTransitionPending')) 'production helper call must pass epoch-bound acceptance, not generic fence'
Assert-Check ($pciRuntime.Contains('if(!forceAttempted||!HasAcceptedTerminationForCurrentEpoch())throw;')) 'only a callback-confirmed accepted submission may be converted to wait-unknown recovery'

$start = Slice-Between $runtime 'void NanaBox::VirtualMachineRuntime::Start(' '    // A new startup never inherits another VM epoch'
Assert-Order $start @('if(m_TerminationAccepted)throw', 'RequireNoVirtualPciTransition();', 'm_VirtualPciLive.reset();') 'startup must reject accepted proof before any reset that could discard its owner'
Assert-Check ($start -match 'if\s*\(\s*!m_VirtualMachineRunning\s*\)\s*(?:\{\s*)?m_VirtualPciLive\.reset\s*\(\s*\)\s*;') 'startup must reset live PCI state only when the virtual machine is not running'

$proofPrepare = Slice-Between $runtimeHeader 'void PrepareOwnedTerminationProof()' '        void ObserveOwnedTerminationAccepted('
Assert-Check ($proofPrepare.Contains('if(m_TerminationAccepted)throw') -and $proofPrepare.Contains('m_TerminationRuntimeId=m_VirtualMachineGuid;m_TerminationGeneration=m_VirtualMachineGeneration;')) 'pre-submit proof must bind exact runtime id/generation and remain retryable before acceptance'
$proofObserve = Slice-Between $runtimeHeader 'void ObserveOwnedTerminationAccepted(UINT_PTR generation)' '        nlohmann::json ExecuteHcsWerReportRequest('
Assert-Check ($proofObserve.Contains('m_TerminationGeneration==generation&&m_VirtualMachineGeneration==generation') -and $proofObserve.Contains('m_TerminationAccepted=true;m_PowerTransitionPending=true;')) 'accepted callback must record only the currently owned generation'

$acceptExit = Slice-Between $runtime 'bool NanaBox::VirtualMachineRuntime::AcceptExit(UINT_PTR Generation)' 'bool NanaBox::VirtualMachineRuntime::CompleteRetainedExit('
Assert-Order $acceptExit @('if (Generation != this->m_VirtualMachineGeneration || !this->m_OwnsVmResources) return false;', 'm_ExitedRuntimeGeneration=Generation;', 'if(m_TerminationGeneration==Generation&&m_TerminationRuntimeId==m_VirtualMachineGuid)', 'm_TerminationAccepted=false;') 'only matching owned exit may clear proof or retire PCI state'

$saveTerminate = Slice-Between $runtime 'Operations.Terminate = [&]()' '    Operations.RollbackError'
Assert-Order $saveTerminate @('PrepareOwnedTerminationProof();', 'this->m_VirtualMachine->Terminate(', 'ObserveOwnedTerminationAccepted(generation);', 'if(TerminateAccepted)TerminateAccepted();') 'saved-state terminate path must share proof before the caller accepted hook'

# Build and run only the focused native-free helper fixture.
$project = [xml](Get-Content -LiteralPath (Join-Path $RepositoryRoot 'NanaBox\NanaBox.vcxproj') -Raw)
$jsonVersionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $jsonVersionNode) { throw 'Could not find the pinned Mile.Json include version.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $jsonVersionNode.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $jsonInclude 'Mile.Json.h') -PathType Leaf)) { throw "Mile.Json include not found: $jsonInclude" }
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$exe = Join-Path $OutputDirectory 'VirtualPciTerminationAccepted.Tests.exe'
$obj = Join-Path $OutputDirectory 'VirtualPciTerminationAccepted.Tests.obj'
$batch = Join-Path $OutputDirectory 'build-termination-accepted-tests.cmd'
foreach ($path in @($RepositoryRoot, $repoNative, $fixture, $jsonInclude, $vcvars, $OutputDirectory)) {
    if ($path -match '[%"!' + "`r`n" + ']') { throw "Unsupported character in compiler path: $path" }
}
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$repoNative" /I"$jsonInclude" "$fixture" /Fo"$obj" /Fe"$exe" /link runtimeobject.lib windowsapp.lib
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM
$stdout = Join-Path $OutputDirectory 'stdout.log'
$stderr = Join-Path $OutputDirectory 'stderr.log'
$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $OutputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '" >"' + $stdout + '" 2>"' + $stderr + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $timedOut = -not $process.WaitForExit(120000)
    if ($timedOut) { try { $process.Kill($true) } catch { }; if (-not $process.WaitForExit(5000)) { throw 'Fixture process did not exit after termination.' } }
    Get-Content -LiteralPath $stdout -ErrorAction SilentlyContinue
    Get-Content -LiteralPath $stderr -ErrorAction SilentlyContinue
    if ($timedOut) { throw 'Accepted-termination fixture timed out after 120 seconds.' }
    if ($process.ExitCode -ne 0) { throw "Accepted-termination fixture failed with exit code $($process.ExitCode)." }
} finally { $process.Dispose() }
Write-Output "PASS $checks source-contract checks and focused C++ fixture. Output: $OutputDirectory"
