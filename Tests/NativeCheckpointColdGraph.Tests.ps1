#Requires -Version 7.0
#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$Executable,
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$OutputDirectory,
    [string]$CheckpointLocation = '',
    [ValidateSet('Disabled','Mirror')][string]$GpuAssignmentMode = 'Disabled'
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
$ancestorAclBefore = @{}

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
function Get-AncestorAclSnapshot {
    $paths = @(($env:SystemDrive + '\'),[Environment]::GetFolderPath('ProgramFiles'),[Environment]::GetFolderPath('CommonApplicationData'))
    $snapshot = @{}
    foreach ($path in $paths) {
        $acl = Get-Acl -LiteralPath $path -ErrorAction Stop
        $sections = [Security.AccessControl.AccessControlSections]::Owner -bor [Security.AccessControl.AccessControlSections]::Group -bor [Security.AccessControl.AccessControlSections]::Access
        $snapshot[[IO.Path]::GetFullPath($path)] = $acl.GetSecurityDescriptorSddlForm($sections)
    }
    return $snapshot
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
function Write-Utf8Json([string]$Path,[object]$Value) {
    [IO.File]::WriteAllText($Path,($Value | ConvertTo-Json -Depth 60),[Text.UTF8Encoding]::new($true))
}
function Assert-RestoreRejectedBeforeJournal([string]$CheckpointId,[string]$ExpectedText) {
    $currentCatalog = Get-CheckpointCatalog
    $snapshot = Join-Path $root ($machineId + '.7b')
    $snapshotHash = (Get-FileHash -LiteralPath $snapshot -Algorithm SHA256).Hash
    $result = Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=@{Version=1;Action='Restore';ExpectedRevision=[uint64]$currentCatalog.Revision;Id=$CheckpointId}} -AllowFailure
    if ($result.Success -ne $false -or [string]$result.Message -notlike "*$ExpectedText*") {
        throw "Malformed checkpoint bindings were not rejected by the expected validation: $($result.Message)"
    }
    if (Test-Path -LiteralPath $journalPath) { throw 'Restore created an operation journal before rejecting malformed disk bindings.' }
    if ((Get-FileHash -LiteralPath $snapshot -Algorithm SHA256).Hash -cne $snapshotHash) {
        throw 'Restore changed the active configuration before rejecting malformed disk bindings.'
    }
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
    $ancestorAclBefore = Get-AncestorAclSnapshot
    foreach ($path in $ancestorAclBefore.Keys) { Write-Audit "Ancestor ACL before: $path $($ancestorAclBefore[$path])" }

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
        Gpu=@{AssignmentMode=$GpuAssignmentMode};NetworkAdapters=@();
        ScsiDevices=@(@{Type='VirtualDisk';Path=$parent;ControllerId='NanaBox Scsi Controller';Location=0});
        ScsiControllers=@(@{Id='NanaBox Scsi Controller';Name='Synthetic SCSI'});
        CheckpointSettings=@{Enabled=$true;Mode='Standard';FallbackToStandard=$false;Automatic=$false;Location=$CheckpointLocation}
    }}
    [IO.File]::WriteAllText($configPath,($config | ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($true))
    $registration = Invoke-RuntimeAction 'Register' @{ConfigurationPath=$configPath;
        Policy=@{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=15;ForceOnTimeout=$false}}
    $machineId = [string]$registration.Id
    if (-not $machineId) { throw 'Register did not return the synthetic machine Id.' }
    $snapshotPath = Join-Path $root ($machineId + '.7b')
    $catalogKey = [NanaBoxCheckpointCatalogKey]::ForPath($snapshotPath)
    $metadataRoot = Join-Path ([IO.Path]::Combine([Environment]::GetFolderPath('CommonApplicationData'),'NanaBox','Checkpoints')) $catalogKey
    $catalogPath = Join-Path $metadataRoot 'catalog.json'
    $journalPath = Join-Path $metadataRoot 'operation.json'
    $bulkRoot = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox.Checkpoints'
    $bulkMachineRoot = Join-Path $bulkRoot $catalogKey
    if (Test-Path -LiteralPath $catalogPath -PathType Leaf) { throw 'Unique synthetic catalog unexpectedly existed before checkpoint actions.' }
    if (Test-Path -LiteralPath $bulkMachineRoot) { throw 'Unique synthetic bulk-storage directory unexpectedly existed before checkpoint actions.' }
    Write-Audit "Default bulk location selected; expected new bulk root: $bulkMachineRoot"
    Write-Audit "Fixed metadata paths: catalog=$catalogPath; journal=$journalPath"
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
    $rawCatalog = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json -Depth 50
    $recordC = @($rawCatalog.Checkpoints | Where-Object { $_.Id -eq $idC })
    if ($recordC.Count -ne 1 -or $recordC[0].Disks.Count -ne 1) { throw 'Retained descendant checkpoint disk record is missing.' }
    $descendantDisk = [string]$recordC[0].Disks[0].Parent
    $records = @($rawCatalog.Checkpoints | Where-Object { $_.Id -eq $idA -or $_.Id -eq $idC })
    if ($records.Count -ne 2) { throw 'Expected ancestor and retained descendant records are missing from the fixed ProgramData catalog.' }
    foreach ($record in $records) {
        foreach ($disk in $record.Disks) {
            $diskPath = [IO.Path]::GetFullPath([string]$disk.Parent)
            if (-not $diskPath.StartsWith($bulkMachineRoot + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) {
                throw "Checkpoint bulk output escaped the expected fallback root: $diskPath"
            }
        }
    }
    if (-not (Test-Path -LiteralPath $catalogPath -PathType Leaf)) { throw 'Checkpoint catalog did not remain in the fixed ProgramData metadata store.' }
    if ((Test-Path -LiteralPath $journalPath) -and [IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($journalPath)) -ne [IO.Path]::GetFullPath($metadataRoot)) {
        throw 'Checkpoint operation journal did not remain in the fixed ProgramData metadata store.'
    }
    Write-Audit "PASS bulk outputs are beneath $bulkMachineRoot; catalog and journal remain under $metadataRoot"
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'2048','41')
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'4096','113')
    $null = Invoke-Helper @('--verify-marker',$descendantDisk,'6144','177')
    $null = Invoke-Helper @('--verify-zero',$descendantDisk,'8192')
    if ($after.CurrentParentId -ne $idA) { throw 'The restored active branch was not reparented to A after deleting B.' }
    Write-Audit "Marker SHA-256: $baseMarker; $aMarker; $bMarker; $cMarker"
    Write-Audit "PASS Create A/B/C, Restore B, Delete internal B; catalog revision=$($after.Revision), retained A/C; no VM was started."
    Write-Audit "PASS active restored branch and retained C branch sector readback; helper SHA outputs recorded in action responses."

    # Feed malformed records through the product Restore action. Keep and
    # restore the exact original catalog bytes around each adversarial case.
    $catalogBeforeBindings = [IO.File]::ReadAllBytes($catalogPath)
    try {
        $catalogForMutation = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json -AsHashtable -Depth 60
        $recordIndex = -1
        for ($index = 0; $index -lt $catalogForMutation.Checkpoints.Count; ++$index) {
            if ([string]$catalogForMutation.Checkpoints[$index].Id -eq $idC) { $recordIndex = $index; break }
        }
        if ($recordIndex -lt 0 -or @($catalogForMutation.Checkpoints[$recordIndex].Disks).Count -ne 1) {
            throw 'The synthetic checkpoint disk record needed for binding tests is missing.'
        }
        $catalogForMutation.Checkpoints[$recordIndex].Disks = @()
        Write-Utf8Json $catalogPath $catalogForMutation
        Assert-RestoreRejectedBeforeJournal $idC 'every virtual disk exactly once'
        Write-Audit 'PASS incomplete checkpoint disk binding rejected before BeginOperation.'

        [IO.File]::WriteAllBytes($catalogPath,$catalogBeforeBindings)
        $catalogForMutation = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json -AsHashtable -Depth 60
        $recordIndex = -1
        for ($index = 0; $index -lt $catalogForMutation.Checkpoints.Count; ++$index) {
            if ([string]$catalogForMutation.Checkpoints[$index].Id -eq $idC) { $recordIndex = $index; break }
        }
        if ($recordIndex -lt 0 -or @($catalogForMutation.Checkpoints[$recordIndex].Disks).Count -ne 1) {
            throw 'The original synthetic checkpoint disk record could not be restored for the duplicate test.'
        }
        $diskBinding = $catalogForMutation.Checkpoints[$recordIndex].Disks[0]
        $catalogForMutation.Checkpoints[$recordIndex].Disks = @($diskBinding,$diskBinding)
        Write-Utf8Json $catalogPath $catalogForMutation
        Assert-RestoreRejectedBeforeJournal $idC 'every virtual disk exactly once'
        Write-Audit 'PASS duplicate checkpoint disk binding rejected before BeginOperation.'
    } finally {
        [IO.File]::WriteAllBytes($catalogPath,$catalogBeforeBindings)
    }

    # Construct one well-formed pending Restore journal whose address mapping
    # is complete but whose saved parent identity is false. Recovery must keep
    # the journal and leave the active configuration untouched.
    $catalog = Get-CheckpointCatalog
    $recoveryCatalog = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json -AsHashtable -Depth 60
    $recoveryRecord = @($recoveryCatalog.Checkpoints | Where-Object { [string]$_.Id -eq $idC })
    if ($recoveryRecord.Count -ne 1 -or $recoveryRecord[0].Disks.Count -ne 1) { throw 'Recovery checkpoint disk binding is missing.' }
    $recoveryDisk = $recoveryRecord[0].Disks[0]
    $badParentInfo = $recoveryDisk.ParentInfo
    $badParentInfo.BackingIdentity = ([string]$badParentInfo.BackingIdentity + '-mismatch')
    $badActiveDisk = $recoveryDisk.Clone()
    $badActiveDisk.ParentInfo = $badParentInfo
    $badActiveDisk.Child = [string]$badActiveDisk.Parent
    $recoveryNext = Get-Content -LiteralPath (Join-Path $root ($machineId + '.7b')) -Raw | ConvertFrom-Json -AsHashtable -Depth 60
    $virtualDevice = @($recoveryNext.NanaBox.ScsiDevices | Where-Object { $_.Type -eq 'VirtualDisk' })
    if ($virtualDevice.Count -ne 1) { throw 'Recovery fixture no longer has exactly one virtual disk.' }
    $virtualDevice[0].Path = [string]$badActiveDisk.Child
    $snapshotForRecovery = Join-Path $root ($machineId + '.7b')
    # Read the UTF-8 BOM as part of the exact configuration content; the
    # coordinator's transaction guard compares the raw bytes including BOM.
    $expectedConfiguration = [Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($snapshotForRecovery))
    $pendingRecovery = @{
        Version=1;OwnerConfiguration=(Join-Path $root ($machineId + '.7b'));Id=[guid]::NewGuid().ToString()
        Kind='Restore';Phase='ConfigurationPublished';BaseRevision=[uint64]$catalog.Revision;Revision=0
        Payload=@{CheckpointId=$idC;ExpectedConfigurationContent=$expectedConfiguration;CreatedDisks=@();
            ArtifactReferenceProtocol=1;NextConfiguration=$recoveryNext;ActiveDisks=@($badActiveDisk)}
    }
    $snapshotHashForRecovery = (Get-FileHash -LiteralPath $snapshotForRecovery -Algorithm SHA256).Hash
    Write-Utf8Json $journalPath $pendingRecovery
    try {
        $recover = Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=@{Version=1;Action='Recover';ExpectedRevision=[uint64]$catalog.Revision}} -AllowFailure
        if ($recover.Success -ne $false -or [string]$recover.Message -notlike '*Checkpoint disk identity changed*') {
            throw "Recovery did not reject the mismatched parent identity: $($recover.Message)"
        }
        if (-not (Test-Path -LiteralPath $journalPath -PathType Leaf)) { throw 'Recovery removed the journal after rejecting a mismatched disk identity.' }
        if ((Get-FileHash -LiteralPath $snapshotForRecovery -Algorithm SHA256).Hash -cne $snapshotHashForRecovery) {
            throw 'Recovery changed the active configuration after rejecting a mismatched disk identity.'
        }
        Write-Audit 'PASS recovery rejected mismatched ParentInfo identity and retained the journal/configuration.'
    } finally {
        Remove-Item -LiteralPath $journalPath -Force -ErrorAction SilentlyContinue
    }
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
    if ($ancestorAclBefore.Count) {
        try {
            $ancestorAclAfter = Get-AncestorAclSnapshot
            foreach ($path in $ancestorAclBefore.Keys) {
                if (-not $ancestorAclAfter.ContainsKey($path) -or $ancestorAclAfter[$path] -cne $ancestorAclBefore[$path]) {
                    Write-Audit "FAIL: public ancestor ACL changed: $path"
                    if (-not $failure) { $failure = "Public ancestor ACL changed: $path" }
                }
                else { Write-Audit "Ancestor ACL unchanged: $path $($ancestorAclAfter[$path])" }
            }
        } catch {
            Write-Audit "FAIL: Could not verify public ancestor ACL after run: $_"
            if (-not $failure) { $failure = "Could not verify public ancestor ACL after run: $_" }
        }
    }
}
if ($failure) { throw "$failure`nDiagnostics retained: $runDirectory" }
