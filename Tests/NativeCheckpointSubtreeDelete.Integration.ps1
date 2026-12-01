#Requires -Version 7.0
[CmdletBinding()]
param(
    [string]$Executable = '',
    [string]$ExpectedExecutableSha256 = '',
    [Parameter(Mandatory)][ValidateNotNullOrEmpty()][string]$OutputDirectory,
    [switch]$PreflightOnly,
    [ValidateSet('Disabled','Mirror')][string]$GpuAssignmentMode = 'Disabled'
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$repo = Split-Path -Parent $PSScriptRoot
if($PreflightOnly){$Executable=''}elseif([string]::IsNullOrWhiteSpace($Executable)){throw 'Executable is required outside PreflightOnly mode.'}
else{$Executable=(Resolve-Path -LiteralPath $Executable -ErrorAction Stop).Path}
if(-not $PreflightOnly){
    if($ExpectedExecutableSha256 -notmatch '\A[0-9a-fA-F]{64}\z'){throw 'ExpectedExecutableSha256 must be explicitly supplied as a 64-hex SHA256 outside PreflightOnly mode.'}
    if([IO.Path]::GetFileName($Executable) -cne 'NanaBox.exe'){throw 'Executable must identify the packaged NanaBox.exe.'}
    $packageRoot=Split-Path -Parent $Executable
    $manifestPath=Join-Path $packageRoot 'package.json'
    $hostPath=Join-Path $packageRoot 'NanaBox.DesktopHost.exe'
    # Validate package files and their ancestors without following reparse points
    # or changing the supplied package. Keep the executable pin independent of its manifest.
    foreach($packageFile in @($Executable,$manifestPath,$hostPath)){
        for($current=$packageFile;$current;){
            $item=Get-Item -LiteralPath $current -Force -ErrorAction Stop
            if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){throw "Package cannot traverse a reparse point: $current"}
            $parent=[IO.Path]::GetDirectoryName($current)
            if($parent -eq $current){break}; $current=$parent
        }
        if(-not(Test-Path -LiteralPath $packageFile -PathType Leaf)){throw "Required package file not found: $packageFile"}
    }
    $manifest=Get-Content -LiteralPath $manifestPath -Raw|ConvertFrom-Json -Depth 20
    if($manifest.Version -ne 1 -or $manifest.Architecture -cne 'x64' -or $manifest.Files -isnot [array]){throw 'Package manifest version/architecture/files mismatch.'}
    foreach($packageFile in @($Executable,$hostPath)){
        $name=[IO.Path]::GetFileName($packageFile)
        $entries=@($manifest.Files|Where-Object{$_.Name -ceq $name})
        if($entries.Count -ne 1){throw "Package manifest must contain exactly one entry for $name"}
        $entry=$entries[0]; $declaredSize=0L
        if($entry.SHA256 -isnot [string] -or $entry.SHA256 -notmatch '\A[0-9a-fA-F]{64}\z' -or
            -not [long]::TryParse([string]$entry.Size,[ref]$declaredSize) -or $declaredSize -le 0){throw "Invalid package size or SHA256 for $name"}
        if($name -ceq 'NanaBox.exe' -and $entry.SHA256 -ine $ExpectedExecutableSha256){throw 'NanaBox.exe manifest hash disagrees with the caller-supplied executable pin.'}
        if((Get-Item -LiteralPath $packageFile -Force).Length -ne $declaredSize){throw "Package size mismatch for $name"}
        $actualHash=(Get-FileHash -LiteralPath $packageFile -Algorithm SHA256).Hash
        if($actualHash -ine $entry.SHA256){throw "Package SHA256 mismatch for $name"}
        if($name -ceq 'NanaBox.exe' -and $actualHash -ine $ExpectedExecutableSha256){throw 'NanaBox.exe SHA256 disagrees with the caller-supplied executable pin.'}
    }
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$runId = [guid]::NewGuid().ToString('N')
$runDirectory = Join-Path $OutputDirectory ('NativeCheckpointSubtreeDelete-' + $runId)
$sourceDirectory = Join-Path $runDirectory 'Source'
$requestDirectory = Join-Path $runDirectory 'Requests'
$resultDirectory = Join-Path $runDirectory 'Results'
$protectedRoot = Join-Path $runDirectory 'Protected'
$helperOutput = Join-Path $runDirectory 'Helper'
$serviceName = 'NanaBox.Runtime.Test-SubtreeDelete-' + $runId
$configName = 'NanaBox.CheckpointSubtree.Test-' + $runId
$configPath = Join-Path $sourceDirectory ('Synthetic-' + $runId + '.7b')
$logPath = Join-Path $runDirectory 'subtree-delete.log'
$serviceInstalled = $false
$registeredId = $null
$machineId = $null
$catalogPath = $null
$journalPath = $null
$metadataRoot = $null
$bulkMachineRoot = $null
$failure = $null
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

function Write-Audit([string]$Message) {
    Add-Content -LiteralPath $logPath -Value ('{0:o} {1}' -f [DateTime]::UtcNow,$Message) -Encoding UTF8
}
function Assert-ChildPath([string]$Candidate,[string]$Parent,[string]$ExpectedLeaf) {
    $c = [IO.Path]::GetFullPath($Candidate).TrimEnd([IO.Path]::DirectorySeparatorChar)
    $p = [IO.Path]::GetFullPath($Parent).TrimEnd([IO.Path]::DirectorySeparatorChar)
    if (-not $c.StartsWith($p + [IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($c) -cne $ExpectedLeaf) { throw "Refusing path outside its unique test scope: $c" }
}
if(-not ('NanaBoxSubtreeDeleteCatalogKey' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
public static class NanaBoxSubtreeDeleteCatalogKey
{
    public static string ForPath(string path)
    {
        var value=Path.GetFullPath(path).ToUpperInvariant();
        unchecked { ulong hash=14695981039346656037UL; foreach(char c in value){hash^=(ushort)c;hash*=1099511628211UL;} return hash.ToString(); }
    }
}
'@
}
function Get-CatalogKey([string]$Path) {
    return [NanaBoxSubtreeDeleteCatalogKey]::ForPath($Path)
}
function Invoke-Process([string]$File,[string[]]$Arguments,[int]$TimeoutMilliseconds=300000) {
    $si = [Diagnostics.ProcessStartInfo]::new(); $si.FileName=$File; $si.UseShellExecute=$false; $si.CreateNoWindow=$true
    $si.WorkingDirectory=$runDirectory; $si.RedirectStandardOutput=$true; $si.RedirectStandardError=$true
    foreach ($argument in $Arguments) { $si.ArgumentList.Add($argument) }
    $process=[Diagnostics.Process]::Start($si); $stdout=$process.StandardOutput.ReadToEndAsync(); $stderr=$process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($TimeoutMilliseconds)) { $process.Kill(); $process.WaitForExit(); throw "Timed out: $File" }
    [pscustomobject]@{ExitCode=$process.ExitCode;Stdout=$stdout.GetAwaiter().GetResult();Stderr=$stderr.GetAwaiter().GetResult()}
}
function Invoke-Helper([string[]]$Arguments) {
    $r=Invoke-Process (Join-Path $helperOutput 'CheckpointVhdxBranchReadbackTests.exe') $Arguments 60000
    if ($r.ExitCode -ne 0) { throw "VHDX helper failed ($($r.ExitCode)): $($r.Stdout) $($r.Stderr)" }
    return $r.Stdout.Trim()
}
function Invoke-RuntimeAction([string]$Action,[hashtable]$Extra=@{},[switch]$AllowFailure) {
    $stem=$Action+'-'+[guid]::NewGuid().ToString('N'); $requestPath=Join-Path $requestDirectory ($stem+'.json'); $resultPath=Join-Path $resultDirectory ($stem+'.json')
    $request=@{Action=$Action;Root=$protectedRoot;ServiceName=$serviceName}; foreach($key in $Extra.Keys){$request[$key]=$Extra[$key]}
    [IO.File]::WriteAllText($requestPath,($request|ConvertTo-Json -Depth 40 -Compress),[Text.UTF8Encoding]::new($true))
    Write-Audit "Request $Action file=$requestPath result=$resultPath"
    $p=Invoke-Process $Executable @('--runtime-service-action',$requestPath,$resultPath) 720000
    if(-not(Test-Path -LiteralPath $resultPath -PathType Leaf)){throw "No result for $Action (exit=$($p.ExitCode)): $($p.Stderr)"}
    $r=Get-Content -LiteralPath $resultPath -Raw|ConvertFrom-Json -Depth 50
    if(($p.ExitCode -ne 0 -or $r.Success -eq $false)-and -not $AllowFailure){throw "$Action failed (exit=$($p.ExitCode), HRESULT=$($r.HResult)): $($r.Message)"}
    return $r
}
function Get-RuntimeMachines {
    $result=Invoke-RuntimeAction 'List'
    if($result.Success -ne $true -or $result.Version -ne 1 -or
        -not $result.PSObject.Properties['Machines'] -or $result.Machines -isnot [array]){
        throw 'Runtime List must return a successful version-1 envelope with a Machines array.'
    }
    foreach($entry in $result.Machines){
        if($null -eq $entry -or $entry -isnot [pscustomobject] -or
            -not $entry.PSObject.Properties['Id'] -or [string]::IsNullOrWhiteSpace([string]$entry.Id)){
            throw 'Runtime List Machines contains a null or malformed VM entry.'
        }
    }
    # Enumerate only the validated Machines array, never the result envelope.
    # Callers capture this output with @() so an empty array remains zero rows.
    return $result.Machines
}
function Get-Catalog {
    $r=Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=@{Version=1;Action='List'}}
    if(-not $r.Success -or -not $r.Catalog){throw 'NativeCheckpoint List did not return a catalog.'}; return $r.Catalog
}
function Invoke-Checkpoint([hashtable]$Request) {
    if(Test-Path -LiteralPath $journalPath){throw 'Refusing a checkpoint mutation while a prior operation journal exists.'}
    Write-Audit "Journal before $($Request.Action): absent"
    $r=Invoke-RuntimeAction 'NativeCheckpoint' @{Id=$machineId;Request=$Request}
    if(-not $r.Success){throw "NativeCheckpoint $($Request.Action) failed: $($r.Message)"}
    if(Test-Path -LiteralPath $journalPath){throw "Completed action left a journal; preserved at $journalPath"}
    Write-Audit "Journal after $($Request.Action): absent; revision=$($r.Catalog.Revision)"
    return $r
}
function Get-ActiveDiskPath {
    $snapshot=Join-Path $protectedRoot ($machineId+'.7b')
    $config=Get-Content -LiteralPath $snapshot -Raw|ConvertFrom-Json -Depth 50
    $disks=@($config.NanaBox.ScsiDevices|Where-Object{$_.Type -eq 'VirtualDisk'})
    if($disks.Count -ne 1){throw 'Synthetic VM must have exactly one virtual disk.'}
    return [IO.Path]::GetFullPath([string]$disks[0].Path)
}
function New-Checkpoint([string]$Name) {
    $c=Get-Catalog
    return Invoke-Checkpoint @{Version=1;Action='Create';ExpectedRevision=[uint64]$c.Revision;Name=$Name;Policy=@{Enabled=$true;Mode='Standard';FallbackToStandard=$false;Automatic=$false;Location=''}}
}
function Wait-Service([string]$Expected,[int]$Seconds=60) {
    $until=[DateTime]::UtcNow.AddSeconds($Seconds)
    do { $s=Get-CimInstance Win32_Service -Filter "Name='$serviceName'" -ErrorAction SilentlyContinue; $state=if($s){[string]$s.State}else{'Absent'}; if($state -eq $Expected){return}; Start-Sleep -Milliseconds 250 } while([DateTime]::UtcNow -lt $until)
    throw "Unique runtime service did not reach $Expected (last=$state)."
}
function Wait-MachineAbsent([int]$Seconds=45) {
    $until=[DateTime]::UtcNow.AddSeconds($Seconds)
    do { if(@(Get-RuntimeMachines|Where-Object{$_.Id -eq $registeredId}).Count -eq 0){return}; Start-Sleep -Milliseconds 250 } while([DateTime]::UtcNow -lt $until)
    throw "Generated VM registration $registeredId did not disappear after Unregister."
}
function Assert-Marker([string]$Disk,[string]$Sector,[string]$Value) { $null=Invoke-Helper @('--verify-marker',$Disk,$Sector,$Value) }
function Assert-Zero([string]$Disk,[string]$Sector) { $null=Invoke-Helper @('--verify-zero',$Disk,$Sector) }
function Write-Json([string]$Path,[object]$Value) { [IO.File]::WriteAllText($Path,($Value|ConvertTo-Json -Depth 60),[Text.UTF8Encoding]::new($true)) }
function Record-JournalState([string]$When) {
    if($journalPath -and (Test-Path -LiteralPath $journalPath -PathType Leaf)) {
        $item=Get-Item -LiteralPath $journalPath; $hash=(Get-FileHash -LiteralPath $journalPath -Algorithm SHA256).Hash
        try {$j=Get-Content -LiteralPath $journalPath -Raw|ConvertFrom-Json -Depth 60; Write-Audit "Journal $When PRESENT kind=$($j.Kind) phase=$($j.Phase) bytes=$($item.Length) sha256=$hash path=$journalPath"}
        catch {Write-Audit "Journal $When PRESENT unreadable bytes=$($item.Length) sha256=$hash path=$journalPath"}
    } elseif($journalPath) { Write-Audit "Journal $When absent path=$journalPath" }
}
function Assert-DisposableDiskPath([string]$Path) {
    $resolved=[IO.Path]::GetFullPath($Path)
    foreach($rootPath in @($runDirectory,$metadataRoot,$bulkMachineRoot)|Where-Object{$_}){
        $prefix=[IO.Path]::GetFullPath($rootPath).TrimEnd([IO.Path]::DirectorySeparatorChar)+[IO.Path]::DirectorySeparatorChar
        if($resolved.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)){return}
    }
    throw "Observed disk path escaped this run's unique roots (run, metadata or per-VM bulk): $resolved"
}
function Assert-PlainTree([string]$Path) {
    $item=Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){throw "Refusing cleanup of reparse-point path: $Path"}
    foreach($child in Get-ChildItem -LiteralPath $Path -Force -Recurse -ErrorAction Stop){
        if(($child.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){throw "Refusing cleanup because a reparse point exists beneath: $($child.FullName)"}
    }
}

function Assert-PlainAncestors([string]$Path) {
    for($current=[IO.Path]::GetFullPath($Path);$current;){
        if(Test-Path -LiteralPath $current){
            $item=Get-Item -LiteralPath $current -Force -ErrorAction Stop
            if(($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0){throw "Runtime fixture cannot traverse a reparse point: $current"}
        }
        $parent=[IO.Path]::GetDirectoryName($current)
        if($parent -eq $current){break}; $current=$parent
    }
}
function Assert-InstalledProtectedRoot {
    Assert-ChildPath $protectedRoot $runDirectory 'Protected'
    Assert-PlainAncestors $protectedRoot
    $item=Get-Item -LiteralPath $protectedRoot -Force -ErrorAction Stop
    if(-not $item.PSIsContainer){throw 'Installed runtime root is not a directory.'}
    $acl=Get-Acl -LiteralPath $protectedRoot
    $trusted=@('S-1-5-18','S-1-5-32-544')
    $owner=$acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if($owner -notin $trusted -or -not $acl.AreAccessRulesProtected){throw 'Installed runtime root lacks a BA/SYSTEM owner or protected DACL.'}
    $rules=@($acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier]))
    if($rules.Count -ne 2){throw 'Installed runtime root must have exactly the SYSTEM and Administrators access rules.'}
    foreach($sid in $trusted){
        $rule=@($rules|Where-Object{$_.IdentityReference.Value -eq $sid})
        if($rule.Count -ne 1 -or $rule[0].AccessControlType -ne [Security.AccessControl.AccessControlType]::Allow -or
            $rule[0].IsInherited -or $rule[0].FileSystemRights -ne [Security.AccessControl.FileSystemRights]::FullControl -or
            $rule[0].InheritanceFlags -ne ([Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit) -or
            $rule[0].PropagationFlags -ne [Security.AccessControl.PropagationFlags]::None){throw "Installed runtime root has an unexpected access rule for $sid"}
    }
    $sddl=$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access -bor [Security.AccessControl.AccessControlSections]::Owner)
    Write-Audit "PASS native Install created the fresh protected root; owner=$owner sddl=$sddl root=$protectedRoot; ancestors checked for reparse points without changing their ACLs."
}

Assert-PlainAncestors $OutputDirectory
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
if(Test-Path -LiteralPath $runDirectory){throw "Random run directory unexpectedly exists; refusing reuse: $runDirectory"}
New-Item -ItemType Directory -Path $runDirectory,$sourceDirectory,$requestDirectory,$resultDirectory,$helperOutput | Out-Null
try {
    # The unique output-owned area is the only path used for the synthetic base VHDX/config/helper.
    Assert-ChildPath $sourceDirectory $runDirectory 'Source'
    Assert-ChildPath $protectedRoot $runDirectory 'Protected'
    Assert-ChildPath $helperOutput $runDirectory 'Helper'
    Assert-PlainAncestors $protectedRoot
    if(Test-Path -LiteralPath $protectedRoot){throw 'Fresh protected root unexpectedly exists before native Install; refusing reuse or ACL repair.'}
    $baseDisk=Join-Path $sourceDirectory ('Base-'+$runId+'.vhdx')
    if(Test-Path -LiteralPath $baseDisk){throw 'Random base disk path unexpectedly existed.'}
    if(-not $PreflightOnly -and -not $admin){throw 'Blocked: full runtime stage requires an elevated PowerShell session; no service or VM action was attempted.'}
    # Keep the ordinary-token probe out of Protected: RuntimeService must create that root
    # itself with its Administrators/SYSTEM ACL before it accepts service data there.
    $probe=Join-Path $runDirectory ('ordinary-permission-probe-'+$runId+'.txt')
    Assert-ChildPath $probe $runDirectory ([IO.Path]::GetFileName($probe))
    [IO.File]::WriteAllText($probe,$runId,[Text.UTF8Encoding]::new($false))
    if([IO.File]::ReadAllText($probe) -cne $runId){throw 'Private output write/read safety probe did not round-trip.'}
    Remove-Item -LiteralPath $probe -Force
    $prospectiveId=[guid]::NewGuid().ToString()
    $prospectiveSnapshot=Join-Path $protectedRoot ($prospectiveId+'.7b')
    $prospectiveKey=Get-CatalogKey $prospectiveSnapshot
    $prospectiveMetadata=Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) ("NanaBox\Checkpoints\"+$prospectiveKey)
    $prospectiveBulk=Join-Path (Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox.Checkpoints') $prospectiveKey
    Assert-ChildPath $prospectiveSnapshot $protectedRoot ($prospectiveId+'.7b')
    Assert-ChildPath $prospectiveMetadata (Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox\Checkpoints') $prospectiveKey
    Assert-ChildPath $prospectiveBulk (Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox.Checkpoints') $prospectiveKey
    if((Test-Path -LiteralPath $prospectiveMetadata) -or (Test-Path -LiteralPath $prospectiveBulk)){throw 'Random prospective catalog/storage scope already exists.'}
    Write-Audit "PASS ordinary-permission preflight runId=$runId; probe=$probe removed; prospective VM=$prospectiveId; metadata=$prospectiveMetadata; per-VM bulk=$prospectiveBulk; no service/VM/VHDX operation attempted."
    if($PreflightOnly){Write-Output "PASS: ordinary-permission path and cleanup preflight. Diagnostics: $runDirectory"; return}

    if(Get-CimInstance Win32_Service -Filter "Name='$serviceName'" -ErrorAction SilentlyContinue){throw 'Random service name already exists; refusing to attach.'}
    # Compile and execute the existing raw-VHDX helper only after the administrator boundary.
    & (Join-Path $PSScriptRoot 'CheckpointVhdxBranchReadback.Tests.ps1') -OutputDirectory $helperOutput -CompileOnly
    if($LASTEXITCODE -ne 0){throw "Helper compilation failed: $LASTEXITCODE"}
    $null=Invoke-Helper @('--create-vhdx',$baseDisk)
    $null=Invoke-Helper @('--write-marker',$baseDisk,'2048','61')
    Assert-Marker $baseDisk '2048' '61'
    Assert-Zero $baseDisk '4096'
    Write-Audit "PASS disposable disk setup restricted to $baseDisk."

    if(Test-Path -LiteralPath $protectedRoot){throw 'Protected root appeared before native Install; refusing reuse or ACL repair.'}
    $serviceInstalled=$true
    $null=Invoke-RuntimeAction 'Install'
    Assert-InstalledProtectedRoot
    Set-Service -Name $serviceName -StartupType Manual -ErrorAction Stop
    $installedService=Get-CimInstance Win32_Service -Filter "Name='$serviceName'" -ErrorAction Stop
    if($installedService.StartMode -ne 'Manual'){throw "Unique test service did not enter Demand/Manual start mode (actual=$($installedService.StartMode))."}
    Write-Audit "Unique test service installed from the hash-verified package and changed to Manual start before VM registration; service=$serviceName root=$protectedRoot"
    Wait-Service 'Running'
    $baselineMachines=@(Get-RuntimeMachines)
    if($baselineMachines.Count -ne 0){throw 'Fresh test-only service root unexpectedly contains VM registrations; refusing to attach.'}
    $baseline=@($baselineMachines|ForEach-Object{[string]$_.Id})
    Write-Audit "PASS fresh runtime List schema and empty baseline; machineCount=$($baselineMachines.Count)"
    Write-Audit 'Baseline inspected only in the newly created service-specific catalog; no other NanaBox SCM service was enumerated or queried.'
    $config=@{NanaBox=@{Type='VirtualMachine';Version=2;Name=$configName;GuestType='Linux';ProcessorCount=1;MemorySize=512;SecureBoot=$false;
        Gpu=@{AssignmentMode=$GpuAssignmentMode};NetworkAdapters=@();ScsiDevices=@(@{Type='VirtualDisk';Path=$baseDisk;ControllerId='NanaBox Scsi Controller';Location=0});
        ScsiControllers=@(@{Id='NanaBox Scsi Controller';Name='Synthetic SCSI'});CheckpointSettings=@{Enabled=$true;Mode='Standard';FallbackToStandard=$false;Automatic=$false;Location=''}}}
    [IO.File]::WriteAllText($configPath,($config|ConvertTo-Json -Depth 30),[Text.UTF8Encoding]::new($true))
    $registration=Invoke-RuntimeAction 'Register' @{ConfigurationPath=$configPath;Policy=@{StartAction='Nothing';StopAction='TurnOff';StartDelaySeconds=0;StopTimeoutSeconds=15;ForceOnTimeout=$false}}
    $machineId=[string]$registration.Id; $registeredId=$machineId
    if($machineId -notmatch '^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$' -or [guid]$machineId -eq [guid]::Empty -or $baseline -contains $machineId){throw 'Registered VM ID is malformed or was present in the pre-run inventory.'}
    $snapshot=Join-Path $protectedRoot ($machineId+'.7b')
    $key=Get-CatalogKey $snapshot
    $metadataRoot=Join-Path ([IO.Path]::Combine([Environment]::GetFolderPath('CommonApplicationData'),'NanaBox','Checkpoints')) $key
    $catalogPath=Join-Path $metadataRoot 'catalog.json'; $journalPath=Join-Path $metadataRoot 'operation.json'
    $bulkParent=Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox.Checkpoints'; $bulkMachineRoot=Join-Path $bulkParent $key
    Assert-ChildPath $metadataRoot (Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox\Checkpoints') $key
    Assert-ChildPath $bulkMachineRoot $bulkParent $key
    if((Test-Path -LiteralPath $metadataRoot) -or (Test-Path -LiteralPath $bulkMachineRoot)){throw 'Unique per-VM catalog/storage path already exists; refusing to use or clean it.'}
    Write-Audit "Isolated IDs runId=$runId config=$configName VM=$machineId service=$serviceName protectedRoot=$protectedRoot sourceDisk=$baseDisk metadataRoot=$metadataRoot perVmBulkRoot=$bulkMachineRoot"
    $machine=@(Get-RuntimeMachines|Where-Object{$_.Id -eq $machineId})
    if($machine.Count -ne 1 -or $machine[0].Phase -ne 'Stopped' -or [int]$machine[0].ProcessId -ne 0){throw 'Synthetic VM is not Stopped/PID 0; refusing checkpoint mutations.'}
    if((Test-Path -LiteralPath $catalogPath) -or (Test-Path -LiteralPath $journalPath)){throw 'Random protected catalog/journal path is not clean before start.'}

    $a=New-Checkpoint 'Subtree-delete A'; $idA=[string]$a.Id
    $null=Invoke-Helper @('--write-marker',(Get-ActiveDiskPath),'4096','113')
    $b=New-Checkpoint 'Subtree-delete B'; $idB=[string]$b.Id
    $null=Invoke-Helper @('--write-marker',(Get-ActiveDiskPath),'6144','177')
    $c=New-Checkpoint 'Subtree-delete C'; $idC=[string]$c.Id
    $null=Invoke-Helper @('--write-marker',(Get-ActiveDiskPath),'8192','211')
    $before=Get-Catalog; $idsBefore=@($before.Checkpoints|ForEach-Object{[string]$_.Id})
    if($idsBefore.Count -ne 3 -or $idsBefore -notcontains $idA -or $idsBefore -notcontains $idB -or $idsBefore -notcontains $idC){throw 'Pre-delete catalog does not contain exactly A -> B -> C.'}
    if(@($idsBefore|Select-Object -Unique).Count -ne 3){throw 'Synthetic checkpoint IDs are not unique.'}
    foreach($record in $before.Checkpoints){foreach($disk in $record.Disks){Assert-DisposableDiskPath ([string]$disk.Parent)}}
    foreach($checkpointId in $idsBefore){$parsedId=[guid]::Empty;if(-not [guid]::TryParse($checkpointId,[ref]$parsedId)){throw "Malformed synthetic checkpoint ID: $checkpointId"}}
    $revisionBefore=[uint64]$before.Revision
    Write-Audit "Pre-delete revision=$revisionBefore ids=$($idsBefore -join ',') currentParent=$($before.CurrentParentId)"
    $deleted=Invoke-Checkpoint @{Version=1;Action='Delete';ExpectedRevision=$revisionBefore;Id=$idB;IncludeDescendants=$true}
    $after=Get-Catalog; $idsAfter=@($after.Checkpoints|ForEach-Object{[string]$_.Id})
    if($idsAfter.Count -ne 1 -or $idsAfter[0] -ne $idA){throw 'Subtree delete did not leave exactly ancestor A in the catalog.'}
    if([uint64]$after.Revision -le $revisionBefore){throw 'Subtree delete did not advance the catalog revision.'}
    if([string]$after.CurrentParentId -ne $idA){throw 'Current parent did not fall back to surviving ancestor A.'}
    if($idsAfter -contains $idB -or $idsAfter -contains $idC){throw 'Deleted branch nodes remain listed.'}
    $active=Get-ActiveDiskPath
    Assert-DisposableDiskPath $active
    Assert-Marker $active '2048' '61'; Assert-Marker $active '4096' '113'; Assert-Marker $active '6144' '177'; Assert-Marker $active '8192' '211'
    $raw=Get-Content -LiteralPath $catalogPath -Raw|ConvertFrom-Json -Depth 60
    $recordA=@($raw.Checkpoints|Where-Object{[string]$_.Id -eq $idA})
    if($recordA.Count -ne 1 -or @($recordA[0].Disks).Count -ne 1){throw 'Retained ancestor A disk binding is missing.'}
    $ancestorDisk=[string]$recordA[0].Disks[0].Parent
    Assert-DisposableDiskPath $ancestorDisk
    Assert-Marker $ancestorDisk '2048' '61'; Assert-Zero $ancestorDisk '4096'; Assert-Zero $ancestorDisk '6144'; Assert-Zero $ancestorDisk '8192'
    foreach($record in $raw.Checkpoints){foreach($disk in $record.Disks){Assert-DisposableDiskPath ([string]$disk.Parent)}}
    Record-JournalState 'after subtree delete'
    if(Test-Path -LiteralPath $journalPath){throw 'Delete returned with a pending journal; leave all generated data in place for recovery.'}
    Write-Audit "PASS IncludeDescendants=true removed B=$idB and C=$idC; A=$idA retained; revision=$($after.Revision); active markers intact; ancestor marker boundary intact."
    Write-Output "PASS: isolated subtree deletion. Diagnostics retained: $runDirectory"
} catch {
    $failure=$_
    if($logPath -and (Test-Path -LiteralPath $logPath)){Write-Audit "FAIL: $failure"}
} finally {
    if($journalPath){Record-JournalState 'final'}
    $pendingJournal=($journalPath -and (Test-Path -LiteralPath $journalPath -PathType Leaf))
    if($pendingJournal){Write-Audit 'Pending journal present: skipped unregister/service removal and all recursive cleanup to preserve recovery state.'}
    elseif($serviceInstalled){
        try {
            if($registeredId){$null=Invoke-RuntimeAction 'Unregister' @{Id=$registeredId}; Wait-MachineAbsent; Write-Audit "Unregistered generated stopped VM $registeredId"}
            $null=Invoke-RuntimeAction 'RemoveService'; Wait-Service 'Absent' 45; Write-Audit 'Unique runtime service removed.'
        } catch {Write-Audit "Cleanup incomplete; retained all data and service state for recovery: $_"; if(-not $failure){$failure=$_}}
    }
    # Fixed-root descendants are purged only after successful delete, no journal, unregister request,
    # and service removal. Never recursively clean on a failure or ambiguous recovery state.
    if(-not $failure -and -not $pendingJournal -and $registeredId -and $journalPath -and -not(Test-Path -LiteralPath $journalPath) -and $metadataRoot -and $bulkMachineRoot){
        try {
            Assert-ChildPath $metadataRoot (Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox\Checkpoints') ([IO.Path]::GetFileName($metadataRoot))
            Assert-ChildPath $bulkMachineRoot (Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox.Checkpoints') ([IO.Path]::GetFileName($bulkMachineRoot))
            if(Test-Path -LiteralPath $journalPath){throw 'Journal appeared during cleanup.'}
            if(Test-Path -LiteralPath $metadataRoot){Assert-PlainTree $metadataRoot}
            if(Test-Path -LiteralPath $bulkMachineRoot){Assert-PlainTree $bulkMachineRoot}
            if(Test-Path -LiteralPath $protectedRoot){Assert-PlainTree $protectedRoot}
            if(Test-Path -LiteralPath $metadataRoot){Remove-Item -LiteralPath $metadataRoot -Recurse -Force}
            if(Test-Path -LiteralPath $bulkMachineRoot){Remove-Item -LiteralPath $bulkMachineRoot -Recurse -Force}
            if(Test-Path -LiteralPath $protectedRoot){Remove-Item -LiteralPath $protectedRoot -Recurse -Force}
            if(Test-Path -LiteralPath $baseDisk){Remove-Item -LiteralPath $baseDisk -Force}
            if(Test-Path -LiteralPath $configPath){Remove-Item -LiteralPath $configPath -Force}
            Write-Audit 'Purged only preflight-absent, generated VM-specific metadata/default bulk root, service root, source disk and config after successful unregister and journal absence.'
        } catch {Write-Audit "Owned-path cleanup failed; retained paths for inspection: $_"; if(-not $failure){$failure=$_}}
    } elseif($metadataRoot -or $registeredId) { Write-Audit 'Failure/uncertain state: retained all generated files, catalog, journal and storage for recovery; no recursive cleanup attempted.' }
}
if($failure){throw "$failure`nDiagnostics and any recovery journal retained under: $runDirectory"}
