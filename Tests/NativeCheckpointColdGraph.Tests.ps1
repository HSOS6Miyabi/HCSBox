#Requires -Version 7.0
#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$Executable,
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$OutputDirectory,
    [string]$CheckpointLocation = ''
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$Executable = (Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$CheckpointLocation = if ([string]::IsNullOrWhiteSpace($CheckpointLocation)) { '' } else { [IO.Path]::GetFullPath($CheckpointLocation) }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$runId = [guid]::NewGuid().ToString('N')
$runDirectory = Join-Path $OutputDirectory ('NativeCheckpointColdGraph-' + $runId)
$sourceDirectory = Join-Path $runDirectory 'Source'
$requestDirectory = Join-Path $runDirectory 'Requests'
$resultDirectory = Join-Path $runDirectory 'Results'
$root = Join-Path $runDirectory 'Protected'
$serviceName = 'NanaBox.Runtime.Test-' + $runId
$configName = 'NanaBox.CheckpointColdGraph.Test-' + $runId
$configPath = Join-Path $sourceDirectory 'SyntheticCheckpoint.7b'
$helperOutput = Join-Path $runDirectory 'Helper'
$logPath = Join-Path $runDirectory 'checkpoint-cold-graph.log'
$serviceInstalled = $false
$machineId = $null
$failure = $null

if (-not ('NanaBoxCheckpointCatalogKey' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
public static class NanaBoxCheckpointCatalogKey
{
    public static string ForPath(string path)
    {
        var value = Path.GetFullPath(path).ToUpperInvariant();
        unchecked
        {
            ulong hash = 14695981039346656037UL;
            foreach (char character in value) { hash ^= (ushort)character; hash *= 1099511628211UL; }
            return hash.ToString();
        }
    }
}
'@
}

function Write-Audit([string]$Message) {
    Add-Content -LiteralPath $logPath -Value ('{0:o} {1}' -f [DateTime]::UtcNow,$Message) -Encoding UTF8
}
function Invoke-Process([string]$File,[string[]]$Arguments,[int]$TimeoutMilliseconds=300000) {
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $File
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.WorkingDirectory = $runDirectory
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $startInfo.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::Start($startInfo)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($TimeoutMilliseconds)) {
        $process.Kill()
        $process.WaitForExit()
        throw "Process timed out: $([IO.Path]::GetFileName($File))"
    }
    return [pscustomobject]@{ ExitCode=$process.ExitCode; Stdout=$stdout.GetAwaiter().GetResult(); Stderr=$stderr.GetAwaiter().GetResult() }
}
function Invoke-Helper([string[]]$Arguments) {
    $result = Invoke-Process (Join-Path $helperOutput 'CheckpointVhdxBranchReadbackTests.exe') $Arguments 60000
    if ($result.ExitCode -ne 0) { throw "Disk helper failed (exit $($result.ExitCode)): $($result.Stderr) $($result.Stdout)" }
    return $result.Stdout.Trim()
}
function Invoke-RuntimeAction([string]$Action,[hashtable]$Extra=@{},[switch]$AllowFailure) {
    $requestPath = Join-Path $requestDirectory ($Action + '-' + [guid]::NewGuid().ToString('N') + '.json')
    $resultPath = Join-Path $resultDirectory ([IO.Path]::GetFileNameWithoutExtension($requestPath) + '.json')
    $request = @{Action=$Action;Root=$root;ServiceName=$serviceName}
    foreach ($key in $Extra.Keys) { $request[$key] = $Extra[$key] }
    [IO.File]::WriteAllText($requestPath,($request | ConvertTo-Json -Depth 30 -Compress),[Text.UTF8Encoding]::new($true))
    Write-Audit "Runtime action $Action"
    $process = Invoke-Process $Executable @('--runtime-service-action',$requestPath,$resultPath) 720000
    if (-not (Test-Path -LiteralPath $resultPath -PathType Leaf)) { throw "Action $Action produced no response (exit $($process.ExitCode)): $($process.Stderr)" }
    $result = Get-Content -LiteralPath $resultPath -Raw | ConvertFrom-Json -Depth 40
    if (($process.ExitCode -ne 0 -or $result.Success -eq $false) -and -not $AllowFailure) {
        throw "Action $Action failed (exit $($process.ExitCode), HRESULT=$($result.HResult)): $($result.Message)"
    }
    return $result
}
function Get-CheckpointCatalog {
    $result = Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=@{Version=1;Action='List'}}
    if (-not $result.Success -or -not $result.Catalog) { throw 'NativeCheckpoint List did not return a catalog.' }
    return $result.Catalog
}
function Invoke-Checkpoint([hashtable]$Request) {
    $result = Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=$Request}
    if (-not $result.Success) { throw "NativeCheckpoint $($Request.Action) was not successful." }
    return $result
}
function Get-ActiveDiskPath {
    $snapshot = Join-Path $root ($machineId + '.7b')
    $configuration = Get-Content -LiteralPath $snapshot -Raw | ConvertFrom-Json -Depth 40
    $disk = @($configuration.NanaBox.ScsiDevices | Where-Object { $_.Type -eq 'VirtualDisk' })
    if ($disk.Count -ne 1) { throw 'Protected snapshot no longer has exactly one synthetic virtual disk.' }
    return [IO.Path]::GetFullPath([string]$disk[0].Path)
}
function Invoke-CheckpointCreate([string]$Name) {
    $catalog = Get-CheckpointCatalog
    return Invoke-Checkpoint @{Version=1;Action='Create';ExpectedRevision=[uint64]$catalog.Revision;Name=$Name;
        Policy=@{Enabled=$true;Mode='Standard';FallbackToStandard=$false;Automatic=$false;Location=''}}
}
function Wait-Service([string]$Expected,[int]$TimeoutSeconds=90) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $service = Get-CimInstance -ClassName Win32_Service -Filter "Name='$serviceName'" -ErrorAction SilentlyContinue
        $state = if ($service) { [string]$service.State } else { 'Absent' }
        if ($state -eq $Expected) { return $service }
        Start-Sleep -Milliseconds 250
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Unique test service did not reach $Expected (last state $state)."
}

New-Item -ItemType Directory -Path $runDirectory,$sourceDirectory,$requestDirectory,$resultDirectory,$helperOutput -Force | Out-Null
try {
    # Compile only the private raw-VHDX marker helper; never relink the application.
    & (Join-Path $PSScriptRoot 'CheckpointVhdxBranchReadback.Tests.ps1') -OutputDirectory $helperOutput -CompileOnly
    if ($LASTEXITCODE -ne 0) { throw "Raw-VHDX helper compilation failed: $LASTEXITCODE" }

    $serviceInstalled = $true
    $null = Invoke-RuntimeAction 'Install'
    $null = Wait-Service 'Running'

    $parent = Join-Path $root 'Base.vhdx'
    $null = Invoke-Helper @('--create-vhdx',$parent)
    $baseMarker = Invoke-Helper @('--write-marker',$parent,'2048','41')
    $config = @{NanaBox=@{
        Type='VirtualMachine';Version=2;Name=$configName;GuestType='Linux';ProcessorCount=1;MemorySize=512;SecureBoot=$false;
        Gpu=@{AssignmentMode='Disabled'};NetworkAdapters=@();
        ScsiDevices=@(@{Type='VirtualDisk';Path=$parent;ControllerId='NanaBox Scsi Controller';Location=0});
        ScsiControllers=@(@{Id='NanaBox Scsi Controller';Name='Synthetic SCSI'});
        CheckpointSettings=@{Enabled=$true;Mode='Standard';FallbackToStandard=$false;Automatic=$false;Location=$CheckpointLocation}
    }}
    [IO.File]::WriteAllText($configPath,($config | ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($true))
    $registration = Invoke-RuntimeAction 'Register' @{ConfigurationPath=$configPath;
        Policy=@{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=15;ForceOnTimeout=$false}}
    $machineId = [string]$registration.Id
    if (-not $machineId) { throw 'Register did not return the synthetic machine Id.' }
    $listed = @(Invoke-RuntimeAction 'List').Machines | Where-Object { $_.Id -eq $machineId }
    if ($listed.Count -ne 1 -or $listed[0].Phase -ne 'Stopped' -or [int]$listed[0].ProcessId -ne 0) {
        throw 'Synthetic VM was not registered in Stopped/PID 0 state; refusing checkpoint mutations.'
    }

    $createdA = Invoke-CheckpointCreate 'Cold graph A'
    $idA = [string]$createdA.Id
    $pathA = Get-ActiveDiskPath
    $aMarker = Invoke-Helper @('--write-marker',$pathA,'4096','113')
    $createdB = Invoke-CheckpointCreate 'Cold graph B'
    $idB = [string]$createdB.Id
    $pathB = Get-ActiveDiskPath
    $bMarker = Invoke-Helper @('--write-marker',$pathB,'6144','177')
    $createdC = Invoke-CheckpointCreate 'Cold graph C'
    $idC = [string]$createdC.Id
    $pathC = Get-ActiveDiskPath
    $cMarker = Invoke-Helper @('--write-marker',$pathC,'8192','211')

    $catalog = Get-CheckpointCatalog
    $null = Invoke-Checkpoint @{Version=1;Action='Restore';ExpectedRevision=[uint64]$catalog.Revision;Id=$idB}
    $restoredPath = Get-ActiveDiskPath
    foreach ($marker in @(@('2048','41'),@('4096','113'))) { $null = Invoke-Helper @('--verify-marker',$restoredPath,$marker[0],$marker[1]) }
    foreach ($sector in @('6144','8192')) { $null = Invoke-Helper @('--verify-zero',$restoredPath,$sector) }

    $catalog = Get-CheckpointCatalog
    $null = Invoke-Checkpoint @{Version=1;Action='Delete';ExpectedRevision=[uint64]$catalog.Revision;Id=$idB;IncludeDescendants=$false}
    $after = Get-CheckpointCatalog
    $ids = @($after.Checkpoints | ForEach-Object { [string]$_.Id })
    if ($ids.Count -ne 2 -or $ids -notcontains $idA -or $ids -notcontains $idC -or $ids -contains $idB) {
        throw 'Deleting the internal checkpoint did not preserve exactly its ancestor and descendant.'
    }
    $activeAfterDelete = Get-ActiveDiskPath
    foreach ($marker in @(@('2048','41'),@('4096','113'))) { $null = Invoke-Helper @('--verify-marker',$activeAfterDelete,$marker[0],$marker[1]) }
    foreach ($sector in @('6144','8192')) { $null = Invoke-Helper @('--verify-zero',$activeAfterDelete,$sector) }

    # Verify the retained descendant's rewritten standalone binding contains its
    # pre-checkpoint state, including B's marker but excluding C's later marker.
    $snapshotPath = Join-Path $root ($machineId + '.7b')
    $catalogKey = [NanaBoxCheckpointCatalogKey]::ForPath($snapshotPath)
    $catalogPath = Join-Path ([IO.Path]::Combine([Environment]::GetFolderPath('CommonApplicationData'),'NanaBox','Checkpoints')) $catalogKey
    $catalogPath = Join-Path $catalogPath 'catalog.json'
    $rawCatalog = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json -Depth 50
    $recordC = @($rawCatalog.Checkpoints | Where-Object { $_.Id -eq $idC })
    if ($recordC.Count -ne 1 -or $recordC[0].Disks.Count -ne 1) { throw 'Retained descendant checkpoint disk record is missing.' }
    $descendantDisk = [string]$recordC[0].Disks[0].Parent
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'2048','41')
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'4096','113')
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'6144','177')
    $null = Invoke-Helper @('--verify-zero',$descendantDisk,'8192')
    if ($after.CurrentParentId -ne $idA) { throw 'The restored active branch was not reparented to A after deleting B.' }
    Write-Audit "Marker SHA-256: $baseMarker; $aMarker; $bMarker; $cMarker"
    Write-Audit "PASS Create A/B/C, Restore B, Delete internal B; catalog revision=$($after.Revision), retained A/C; no VM was started."
    Write-Audit "PASS active restored branch and retained C branch sector readback; helper SHA outputs recorded in action responses."
    Write-Output "PASS: cold native checkpoint graph transaction. Diagnostics: $runDirectory"
} catch {
    $failure = $_
    Write-Audit "FAIL: $failure"
} finally {
    if ($serviceInstalled) {
        try {
            $null = Invoke-RuntimeAction 'RemoveService'
            $null = Wait-Service 'Absent' 45
            Write-Audit 'Unique runtime service removed; private test files and journal retained.'
        } catch { Write-Audit "Cleanup failure removing unique runtime service: $_" }
    }
}
if ($failure) { throw "$failure`nDiagnostics retained: $runDirectory" }
