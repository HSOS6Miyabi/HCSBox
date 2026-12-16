# Run in the Windows guest as administrator.
#requires -Version 7.0
#requires -RunAsAdministrator
param(
    [switch]$EnableFileExchange,
    [switch]$AllowClockSet,
    [switch]$EnableDnsTunnel,
    [switch]$EnableUnicodeInput,
    [string]$NativeExecutable,
    [switch]$EnableGuestFilesystem,
    [switch]$AllowGuestFilesystemWrite,
    [string]$FilesystemExecutable,
    [switch]$EnableCheckpointQuiesce,
    [string]$CheckpointVssExecutable,
    [switch]$PreserveServiceArguments
)
$ErrorActionPreference = 'Stop'
if ($PreserveServiceArguments -and ($EnableGuestFilesystem -or $EnableCheckpointQuiesce)) {
    throw 'Core maintenance cannot modify independent guest providers.'
}
if ($CheckpointVssExecutable -and -not $EnableCheckpointQuiesce) {
    throw 'A checkpoint VSS executable requires -EnableCheckpointQuiesce.'
}
function Open-ProtectedCheckpointInstaller([string]$Path) {
    $trusted=@('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
    $current=[IO.Path]::GetFullPath($Path); $depth=0
    while ($current) {
        $item=Get-Item -LiteralPath $current -Force
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or ($depth -eq 0 -and $item.PSIsContainer)) {
            throw 'Checkpoint setup requires a regular protected installer without linked ancestors.'
        }
        $acl=Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) {
            throw 'The checkpoint installer or an ancestor has an untrusted owner.'
        }
        $mutation=[Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation=$mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) {
                throw 'The checkpoint installer or an ancestor permits untrusted modification.'
            }
        }
        if (++$depth -gt 128) { throw 'The checkpoint installer path is too deep.' }
        $parent=[IO.Directory]::GetParent($current); if (-not $parent) { break }; $current=$parent.FullName
    }
    return [IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
}
if ($EnableCheckpointQuiesce) {
    if (-not [Environment]::Is64BitProcess) { throw 'Use native 64-bit PowerShell for checkpoint setup.' }
    $checkpointArchitecture=[Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    if (-not $CheckpointVssExecutable) {
        $CheckpointVssExecutable=switch ($checkpointArchitecture) {
            X64 { Join-Path $PSScriptRoot 'nanabox-guest-vss.exe' }
            Arm64 { Join-Path $PSScriptRoot 'arm64\nanabox-guest-vss.exe' }
            default { throw 'Checkpoint quiescing requires a supported native Windows guest architecture.' }
        }
    }
    $checkpointSource=Get-Item -LiteralPath $CheckpointVssExecutable -Force
    if ($checkpointSource.PSIsContainer -or ($checkpointSource.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Provide a regular native guest VSS provider executable.'
    }
    $CheckpointVssExecutable=$checkpointSource.FullName
    $checkpointInstaller=Join-Path $PSScriptRoot 'InstallWindowsGuestCheckpoint.ps1'
    $checkpointInstallerPin=Open-ProtectedCheckpointInstaller $checkpointInstaller
    try { & $checkpointInstaller -Executable $CheckpointVssExecutable }
    finally { $checkpointInstallerPin.Dispose() }
    # Registration does not freeze volumes or prove writer consistency.
}
if (($AllowGuestFilesystemWrite -or $FilesystemExecutable) -and -not $EnableGuestFilesystem) {
    throw 'Guest filesystem options require -EnableGuestFilesystem.'
}
if ($EnableGuestFilesystem) {
    if (-not $FilesystemExecutable) {
        $filesystemArch = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
        $FilesystemExecutable = switch ($filesystemArch) {
            X64 { Join-Path $PSScriptRoot 'nanabox-guest-files.exe' }
            Arm64 { Join-Path $PSScriptRoot 'arm64\nanabox-guest-files.exe' }
            default { throw "Unsupported guest filesystem architecture: $filesystemArch" }
        }
    }
    $filesystemSource = Get-Item -LiteralPath $FilesystemExecutable -Force
    if ($filesystemSource.PSIsContainer -or ($filesystemSource.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Provide a regular guest filesystem server executable.'
    }
    $FilesystemExecutable = $filesystemSource.FullName
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'InstallWindowsGuestFilesystem.ps1') -PathType Leaf)) {
        throw 'The guest filesystem installer is missing.'
    }
}
if (-not $NativeExecutable) {
    $architecture = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    $NativeExecutable = if ($architecture -eq 'Arm64') {
        Join-Path $PSScriptRoot 'arm64\nanabox-guest-tool.exe'
    } elseif ($architecture -eq 'X64') {
        Join-Path $PSScriptRoot 'nanabox-guest-tool.exe'
    } else { throw "Unsupported Windows guest architecture: $architecture" }
}
$NativeExecutable = (Resolve-Path -LiteralPath $NativeExecutable).Path
& $NativeExecutable --self-test
if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool self-test failed.' }

function Initialize-ProtectedDirectory([string]$Path,[switch]$UserExecute) {
    $admins = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-32-544')
    $system = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-18')
    $exists = Test-Path -LiteralPath $Path
    if ($exists) {
        $item = Get-Item -LiteralPath $Path -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unsafe service directory: $Path"
        }
        $owner = (Get-Acl -LiteralPath $Path).GetOwner([System.Security.Principal.SecurityIdentifier])
        if ($owner -ne $admins -and $owner -ne $system) {
            throw "Directory must be owned by Administrators or SYSTEM: $Path"
        }
    } else {
        New-Item -ItemType Directory -Path $Path | Out-Null
    }
    $acl = [System.Security.AccessControl.DirectorySecurity]::new()
    $acl.SetAccessRuleProtection($true,$false)
    $acl.SetOwner($admins)
    foreach ($sid in @($admins,$system)) {
        $rule = [System.Security.AccessControl.FileSystemAccessRule]::new(
            $sid,'FullControl','ContainerInherit, ObjectInherit','None','Allow')
        $acl.AddAccessRule($rule)
    }
    if ($UserExecute) {
        $users = [System.Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
        $acl.AddAccessRule([System.Security.AccessControl.FileSystemAccessRule]::new(
            $users,'ReadAndExecute','ContainerInherit, ObjectInherit','None','Allow'))
    }
    Set-Acl -LiteralPath $Path -AclObject $acl
}

# Upgrade only an already owned portable registration. Leave SCM settings,
# recovery policy, scheduled tasks, ACLs, and independent providers alone.
function Invoke-PreservedServiceUpgrade([string]$Binary, [string]$Uninstaller, [string]$NativeTarget, [string]$RemoveTarget) {
    $work = Join-Path (Split-Path -Parent $NativeTarget) ('.upgrade-' + [Guid]::NewGuid().ToString('N'))
    $services = @('NanaBoxGuestNetwork','NanaBoxGuestTool')
    $initial = @{}
    foreach ($name in $services) {
        $state = (Get-Service -Name $name).Status.ToString()
        if ($state -notin @('Running','Stopped')) { throw "Wait for $name to settle before upgrading." }
        $initial[$name] = $state
    }
    $targets = @(
        @{ Target=$NativeTarget; Source=$Binary; Stage=(Join-Path $work 'new.exe'); Backup=(Join-Path $work 'previous.exe'); Changed=$false }
        @{ Target=$RemoveTarget; Source=$Uninstaller; Stage=(Join-Path $work 'new.ps1'); Backup=(Join-Path $work 'previous.ps1'); Changed=$false }
    )
    $recoveryFailed = $false
    $stopping = $false
    New-Item -ItemType Directory -Path $work | Out-Null
    try {
        foreach ($entry in $targets) {
            $entry.Existed = Test-Path -LiteralPath $entry.Target -PathType Leaf
            [IO.File]::Copy($entry.Source,$entry.Stage)
        }
        $stopping = $true
        foreach ($name in $services) {
            if ($initial[$name] -eq 'Running') {
                Stop-Service -Name $name
                (Get-Service -Name $name).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
            }
        }
        foreach ($entry in $targets) {
            if ($entry.Existed) { [IO.File]::Replace($entry.Stage,$entry.Target,$entry.Backup) }
            else { [IO.File]::Move($entry.Stage,$entry.Target) }
            $entry.Changed = $true
        }
        foreach ($name in $services) {
            if ($initial[$name] -eq 'Running') {
                Start-Service -Name $name
                (Get-Service -Name $name).WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
            }
        }
    } catch {
        $upgradeError = $_
        if ($stopping) {
            try {
                if (($targets.Changed -contains $true) -or
                    (@($targets | Where-Object { Test-Path -LiteralPath $_.Backup -PathType Leaf }).Count -gt 0)) {
                    foreach ($name in $services) {
                        if ((Get-Service -Name $name).Status.ToString() -ne 'Stopped') {
                            Stop-Service -Name $name
                            (Get-Service -Name $name).WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
                        }
                    }
                    foreach ($entry in $targets) {
                        # A failed Replace may already have made a backup.
                        if (Test-Path -LiteralPath $entry.Backup -PathType Leaf) {
                            [IO.File]::Move($entry.Backup,$entry.Target,$true)
                        } elseif ($entry.Changed -and !$entry.Existed) {
                            [IO.File]::Delete($entry.Target)
                        }
                    }
                }
                foreach ($name in $services) {
                    if ($initial[$name] -eq 'Running' -and (Get-Service -Name $name).Status.ToString() -ne 'Running') {
                        Start-Service -Name $name
                        (Get-Service -Name $name).WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
                    }
                }
            } catch {
                $recoveryFailed = $true
                throw "Guest Tool upgrade failed: $upgradeError. Rollback failed: $_. Repair files retained at $work."
            }
        }
        throw $upgradeError
    } finally {
        if (!$recoveryFailed) {
            foreach ($entry in $targets) {
                [IO.File]::Delete($entry.Stage)
                [IO.File]::Delete($entry.Backup)
            }
            [IO.Directory]::Delete($work)
        }
    }
}

$nativeDir = Join-Path $env:ProgramFiles 'NanaBox GuestTool'
$nativeTarget = Join-Path $nativeDir 'nanabox-guest-tool.exe'
if ($PreserveServiceArguments) {
    # Preserve registrations only for this installation. Leave independent
    # filesystem and VSS providers in place during core upgrades.
    $core = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestTool'"
    $network = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestNetwork'"
    $prefix = '"' + $nativeTarget + '" '
    foreach ($registration in @($core,$network)) {
        if (!$registration -or !$registration.PathName.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) {
            throw 'Cannot preserve a missing or unrelated service registration.'
        }
    }
    $incomingUninstall = Join-Path $PSScriptRoot 'UninstallWindowsGuest.ps1'
    $installedUninstall = Join-Path $nativeDir 'UninstallWindowsGuest.ps1'
    $pin = Open-ProtectedCheckpointInstaller $nativeTarget
    $pin.Dispose()
    if ((Test-Path -LiteralPath $installedUninstall) -or (Get-Item -LiteralPath $installedUninstall -Force -ErrorAction SilentlyContinue)) {
        $pin = Open-ProtectedCheckpointInstaller $installedUninstall
        $pin.Dispose()
    }
    Invoke-PreservedServiceUpgrade $NativeExecutable $incomingUninstall $nativeTarget $installedUninstall
    Write-Host 'NanaBox Guest Tool upgraded; existing service settings retained.'
    return
}
$legacyTaskName = 'NanaBox Guest Network Service'
$legacyTaskPath = '\'
$legacyDir = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) $legacyTaskName
$legacyScript = Join-Path $legacyDir 'gns.py'
$legacyExchange = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox Guest Exchange'
$legacyArguments = @('-I "{0}" serve' -f $legacyScript)
foreach ($suffix in @((' --exchange-root "{0}"' -f $legacyExchange), ' --allow-clock-set', ' --dns-tunnel')) {
    $legacyArguments += @($legacyArguments | ForEach-Object { $_ + $suffix })
}

function Get-OwnedLegacyGuestTask {
    # Enumerate with errors surfaced, then select the exact historical root task.
    $taskMatches = @(Get-ScheduledTask -ErrorAction Stop | Where-Object {
        $_.TaskPath -eq $legacyTaskPath -and $_.TaskName -eq $legacyTaskName
    })
    if (!$taskMatches.Count) { return }
    if ($taskMatches.Count -ne 1) { throw 'The legacy root Guest Tool task is ambiguous.' }
    $task = $taskMatches[0]
    $actions = @($task.Actions)
    $triggers = @($task.Triggers)
    if ($actions.Count -ne 1 -or $triggers.Count -ne 1 -or
        $triggers[0].CimClass.CimClassName -ne 'MSFT_TaskBootTrigger' -or $task.Principal.UserId -notin @('SYSTEM','NT AUTHORITY\SYSTEM','S-1-5-18') -or
        $task.Principal.LogonType -ne 'ServiceAccount' -or $task.Principal.RunLevel -ne 'Highest') {
        throw 'The legacy root Guest Tool task is foreign or customized.'
    }
    $action = $actions[0]
    $execute = [string]$action.Execute
    $programDirs = @([Environment]::GetFolderPath('ProgramFiles'), [Environment]::GetFolderPath('ProgramFilesX86')) |
        Where-Object { $_ }
    if (!$execute -or -not [IO.Path]::IsPathRooted($execute) -or
        -not [string]::Equals([IO.Path]::GetFullPath($execute), $execute, [StringComparison]::OrdinalIgnoreCase) -or
        -not @($programDirs | Where-Object { $execute.StartsWith($_.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) }).Count -or
        -not [string]::Equals($action.WorkingDirectory, $legacyDir, [StringComparison]::OrdinalIgnoreCase) -or
        $action.Arguments -cnotin $legacyArguments) {
        throw 'The legacy root Guest Tool task does not match the original installer command.'
    }
    return $task
}

function Get-ReviewedLegacyGuestTask($PreviouslyReviewed) {
    $current = Get-OwnedLegacyGuestTask
    if (($null -eq $current) -ne ($null -eq $PreviouslyReviewed)) {
        throw 'The legacy Guest Tool registration changed after review; it was retained.'
    }
    if ($current) {
        $before = @($PreviouslyReviewed.Actions)[0]
        $after = @($current.Actions)[0]
        if (-not [string]::Equals($before.Execute, $after.Execute, [StringComparison]::OrdinalIgnoreCase) -or
            $before.Arguments -cne $after.Arguments) {
            throw 'The legacy Guest Tool action changed after review; it was retained.'
        }
    }
    return $current
}
$reviewedLegacy = Get-OwnedLegacyGuestTask
Initialize-ProtectedDirectory $nativeDir -UserExecute:$EnableUnicodeInput
$uninstaller = Join-Path $PSScriptRoot 'UninstallWindowsGuest.ps1'
$removeTarget = Join-Path $nativeDir 'UninstallWindowsGuest.ps1'
if (Test-Path -LiteralPath $uninstaller -PathType Leaf) {
    $temporary = Join-Path $nativeDir ([Guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::Copy($uninstaller,$temporary)
        [IO.File]::Move($temporary,$removeTarget,$true)
    } finally { [IO.File]::Delete($temporary) }
}
$nativeArgs = '--service'
if ($EnableFileExchange) {
    $exchange = Join-Path $env:ProgramData 'NanaBox Guest Exchange'
    Initialize-ProtectedDirectory $exchange
    $nativeArgs += ' --exchange-root "{0}"' -f $exchange
}
if ($AllowClockSet) { $nativeArgs += ' --allow-clock-set' }
if ($EnableUnicodeInput) { $nativeArgs += ' --allow-unicode-input' }
if ($EnableCheckpointQuiesce) { $nativeArgs += ' --allow-checkpoint-quiesce' }

$networkService = Get-Service -Name 'NanaBoxGuestNetwork' -ErrorAction SilentlyContinue
if ($networkService -and $networkService.Status -ne 'Stopped') {
    Stop-Service -Name 'NanaBoxGuestNetwork'
    (Get-Service -Name 'NanaBoxGuestNetwork').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
}
$task = Get-ReviewedLegacyGuestTask $reviewedLegacy
if ($task -and $task.State -eq 'Running') {
    Stop-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath -ErrorAction Stop
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    do {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Previous guest service did not stop; the legacy task was retained.' }
        Start-Sleep -Milliseconds 200
        $task = Get-ReviewedLegacyGuestTask $reviewedLegacy
    } while ($task.State -eq 'Running')
}
if ($task -and $task.State -notin @('Ready','Disabled')) {
    throw 'The legacy Guest Tool task is not confirmed stopped; it was retained.'
}
$nativeService = Get-Service -Name 'NanaBoxGuestTool' -ErrorAction SilentlyContinue
if ($nativeService -and $nativeService.Status -ne 'Stopped') {
    Stop-Service -Name 'NanaBoxGuestTool'
    (Get-Service -Name 'NanaBoxGuestTool').WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
}
if (Test-Path -LiteralPath $nativeTarget) {
    if ((Get-Item -LiteralPath $nativeTarget -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Unsafe native GuestTool path.'
    }
}
Copy-Item -LiteralPath $NativeExecutable -Destination $nativeTarget -Force
$serviceImage = '"' + $nativeTarget + '" ' + $nativeArgs
if (!$PreserveServiceArguments) {
    if ($nativeService) {
        & sc.exe config NanaBoxGuestTool binPath= $serviceImage start= auto
    } else {
        & sc.exe create NanaBoxGuestTool binPath= $serviceImage start= auto DisplayName= 'NanaBox GuestTool'
    }
    if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool service registration failed.' }
}
& sc.exe failure NanaBoxGuestTool reset= 86400 actions= restart/5000/restart/10000/restart/30000
if ($LASTEXITCODE -ne 0) { throw 'Native GuestTool recovery configuration failed.' }
$networkImage = '"' + $nativeTarget + '" --service --network'
if ($EnableDnsTunnel) { $networkImage += ' --dns-tunnel' }
if (!$PreserveServiceArguments) {
    if ($networkService) {
        & sc.exe config NanaBoxGuestNetwork binPath= $networkImage start= auto
    } else {
        & sc.exe create NanaBoxGuestNetwork binPath= $networkImage start= auto DisplayName= 'NanaBox Guest Network'
    }
    if ($LASTEXITCODE -ne 0) { throw 'Native network service registration failed.' }
}
& sc.exe failure NanaBoxGuestNetwork reset= 86400 actions= restart/5000/restart/10000/restart/30000
if ($LASTEXITCODE -ne 0) { throw 'Native network service recovery configuration failed.' }
Start-Service -Name 'NanaBoxGuestNetwork'
(Get-Service -Name 'NanaBoxGuestNetwork').WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
Start-Service -Name 'NanaBoxGuestTool'
(Get-Service -Name 'NanaBoxGuestTool').WaitForStatus('Running',[TimeSpan]::FromSeconds(30))
# Retain the reviewed registration until both native services are Running.
$task = Get-ReviewedLegacyGuestTask $reviewedLegacy
if ($task) {
    if ($task.State -notin @('Ready','Disabled')) {
        throw 'The replacement services started, but the legacy task is not confirmed stopped; it was retained.'
    }
    Unregister-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath -Confirm:$false -ErrorAction Stop
    if (Get-OwnedLegacyGuestTask) { throw 'The replacement services started, but legacy task removal was not confirmed.' }
}
if ($EnableGuestFilesystem) {
    & (Join-Path $PSScriptRoot 'InstallWindowsGuestFilesystem.ps1') -Executable $FilesystemExecutable -AllowWrite:$AllowGuestFilesystemWrite
}
Write-Host 'NanaBox Guest Tool setup completed. Service and host connection readiness are not verified by this installer.'
