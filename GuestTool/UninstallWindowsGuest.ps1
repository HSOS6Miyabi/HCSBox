# Run as administrator in the Windows guest.
$ErrorActionPreference = 'Stop'
$nativeDir = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox GuestTool'
$nativeFile = Join-Path $nativeDir 'nanabox-guest-tool.exe'
$removeTarget = Join-Path $nativeDir 'UninstallWindowsGuest.ps1'
$nativeCommand = '"' + $nativeFile + '" --service'
$exchange = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'NanaBox Guest Exchange'
# Enumerate only the exact ordered combinations InstallWindowsGuest.ps1 emits.
# Do not accept an arbitrary trailing argument or a different exchange path.
$coreCommands = @($nativeCommand)
foreach ($suffix in @(
    (' --exchange-root "{0}"' -f $exchange),
    ' --allow-clock-set',
    ' --allow-unicode-input',
    ' --allow-checkpoint-quiesce'
)) {
    $coreCommands += @($coreCommands | ForEach-Object { $_ + $suffix })
}
$networkCommands = @(
    ($nativeCommand + ' --network'),
    ($nativeCommand + ' --network --dns-tunnel')
)

function Get-OwnedNativeGuestService([string]$Name, [string[]]$ExpectedCommands) {
    $registration = Get-CimInstance Win32_Service -Filter "Name='$Name'" -ErrorAction Stop
    if ($null -eq $registration) { return }
    foreach ($expected in $ExpectedCommands) {
        if ([string]::Equals($registration.PathName, $expected, [StringComparison]::OrdinalIgnoreCase)) {
            return $registration
        }
    }
    throw "Guest Tool service $Name has a foreign or customized command; nothing will be removed for it."
}

function Assert-NativeGuestDirectory {
    $item = Get-Item -LiteralPath $nativeDir -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Unsafe native GuestTool directory.'
    }
    $acl = Get-Acl -LiteralPath $nativeDir
    $trusted = @('S-1-5-18', 'S-1-5-32-544')
    if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) {
        throw 'Untrusted native GuestTool directory owner.'
    }
    $mutation = [Security.AccessControl.FileSystemRights]'Write, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
    foreach ($rule in $acl.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
        if ($rule.AccessControlType -eq 'Allow' -and ($rule.FileSystemRights -band $mutation) -and
            $rule.IdentityReference.Value -notin $trusted) {
            throw 'The native GuestTool directory permits untrusted modification.'
        }
    }
    foreach ($target in @($nativeFile, $removeTarget)) {
        if (Test-Path -LiteralPath $target) {
            $file = Get-Item -LiteralPath $target -Force
            if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw 'Unsafe native GuestTool payload.'
            }
        }
    }
}

# Review both supported names before touching either, including when only one
# default registration remains. Failure to query is not proof of absence.
$ownedNetwork = Get-OwnedNativeGuestService 'NanaBoxGuestNetwork' $networkCommands
$ownedCore = Get-OwnedNativeGuestService 'NanaBoxGuestTool' $coreCommands
if ($ownedNetwork -or $ownedCore -or (Test-Path -LiteralPath $nativeDir)) { Assert-NativeGuestDirectory }
$legacyTaskName = 'NanaBox Guest Network Service'
$legacyTaskPath = '\'
$legacyDir = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) $legacyTaskName
$legacyScript = Join-Path $legacyDir 'gns.py'
$legacyArguments = @('-I "{0}" serve' -f $legacyScript)
foreach ($suffix in @((' --exchange-root "{0}"' -f $exchange), ' --allow-clock-set', ' --dns-tunnel')) {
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

function Assert-LegacyGuestPayload {
    if (Test-Path -LiteralPath $legacyDir) {
        $item = Get-Item -LiteralPath $legacyDir -Force
        if (!$item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unsafe legacy Guest Tool directory.'
        }
    }
    if (Test-Path -LiteralPath $legacyScript) {
        $file = Get-Item -LiteralPath $legacyScript -Force
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unsafe legacy Guest Tool script.'
        }
    }
}
$ownedLegacy = Get-OwnedLegacyGuestTask
if ($ownedLegacy) { Assert-LegacyGuestPayload }

$filesystem = Get-Service -Name 'NanaBoxGuestFiles' -ErrorAction SilentlyContinue
if ($filesystem) {
    $filesystemDirectory = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox GuestTool'
    $filesystemTarget = Join-Path $filesystemDirectory 'nanabox-guest-files.exe'
    $filesystemItem = Get-Item -LiteralPath $filesystemDirectory -Force
    if (-not $filesystemItem.PSIsContainer -or ($filesystemItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Unsafe guest filesystem installation directory.'
    }
    $filesystemAcl = Get-Acl -LiteralPath $filesystemDirectory
    $filesystemOwner = $filesystemAcl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if ($filesystemOwner -notin @('S-1-5-18', 'S-1-5-32-544')) { throw 'Untrusted guest filesystem directory owner.' }
    $filesystemMutation = [Security.AccessControl.FileSystemRights]'Write, Delete, DeleteSubdirectoriesAndFiles, ChangePermissions, TakeOwnership'
    foreach ($rule in $filesystemAcl.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
        if ($rule.AccessControlType -eq 'Allow' -and ($rule.FileSystemRights -band $filesystemMutation) -and
            $rule.IdentityReference.Value -notin @('S-1-5-18', 'S-1-5-32-544')) {
            throw 'The guest filesystem directory permits untrusted modification.'
        }
    }
    $filesystemRegistration = Get-CimInstance Win32_Service -Filter "Name='NanaBoxGuestFiles'"
    if (-not $filesystemRegistration -or -not $filesystemRegistration.PathName.StartsWith(('"' + $filesystemTarget + '" '), [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The guest filesystem service belongs to another executable.'
    }
    if (Test-Path -LiteralPath $filesystemTarget) {
        $filesystemBinary = Get-Item -LiteralPath $filesystemTarget -Force
        if ($filesystemBinary.PSIsContainer -or ($filesystemBinary.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Unsafe guest filesystem executable.'
        }
    }
    if ($filesystem.Status -ne 'Stopped') {
        Stop-Service -Name 'NanaBoxGuestFiles'
        (Get-Service -Name 'NanaBoxGuestFiles').WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    }
    & sc.exe delete NanaBoxGuestFiles
    if ($LASTEXITCODE -ne 0) { throw 'Guest filesystem service deletion failed.' }
    if (Test-Path -LiteralPath $filesystemTarget) { Remove-Item -LiteralPath $filesystemTarget -Force }
}
function Remove-OwnedNativeGuestService([string]$Name, [string[]]$ExpectedCommands) {
    if (-not (Get-OwnedNativeGuestService $Name $ExpectedCommands)) { return }
    $service = Get-Service -Name $Name -ErrorAction Stop
    try {
        if ($service.Status -ne 'Stopped') {
            Stop-Service -Name $Name -ErrorAction Stop
            $service.WaitForStatus('Stopped',[TimeSpan]::FromSeconds(30))
        }
        $service.Refresh()
        if ($service.Status -ne 'Stopped') { throw "Guest Tool service $Name is not confirmed stopped." }
    } finally {
        # Do not keep an SCM handle alive when sc.exe deletes the service.
        $service.Dispose()
    }
    if (-not (Get-OwnedNativeGuestService $Name $ExpectedCommands)) { return }
    & sc.exe delete $Name
    if ($LASTEXITCODE -ne 0) { throw "Guest Tool service $Name deletion failed." }
}
if ($ownedNetwork) { Remove-OwnedNativeGuestService 'NanaBoxGuestNetwork' $networkCommands }
if ($ownedCore) { Remove-OwnedNativeGuestService 'NanaBoxGuestTool' $coreCommands }
if (Test-Path -LiteralPath $nativeDir) {
    Assert-NativeGuestDirectory
    # Re-read ownership before removing payload; a newly appeared service is
    # not part of the original uninstall operation.
    if ((Get-OwnedNativeGuestService 'NanaBoxGuestNetwork' $networkCommands) -or
        (Get-OwnedNativeGuestService 'NanaBoxGuestTool' $coreCommands)) {
        throw 'A native GuestTool registration still exists. The payload has been retained.'
    }
    if (Test-Path -LiteralPath $nativeFile -PathType Leaf) { Remove-Item -LiteralPath $nativeFile -Force }
    if (Test-Path -LiteralPath $removeTarget -PathType Leaf) { Remove-Item -LiteralPath $removeTarget -Force }
    if (-not (Get-ChildItem -LiteralPath $nativeDir -Force)) { Remove-Item -LiteralPath $nativeDir }
}
if ($ownedLegacy) {
    $task = Get-OwnedLegacyGuestTask
    if (!$task) { throw 'The owned legacy task disappeared during uninstall. Its script was retained.' }
    if ($task.State -eq 'Running') {
        Stop-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath -ErrorAction Stop
        $deadline = [DateTime]::UtcNow.AddSeconds(30)
        do {
            if ([DateTime]::UtcNow -ge $deadline) { throw 'Legacy guest service did not stop.' }
            Start-Sleep -Milliseconds 200
            $task = Get-OwnedLegacyGuestTask
            if (!$task) { throw 'The owned legacy task disappeared during stop. Its script was retained.' }
        } while ($task.State -eq 'Running')
    }
    if ($task.State -notin @('Ready','Disabled')) { throw 'Legacy guest task is not confirmed stopped.' }
    Assert-LegacyGuestPayload
    Unregister-ScheduledTask -TaskName $legacyTaskName -TaskPath $legacyTaskPath -Confirm:$false -ErrorAction Stop
    if (Get-OwnedLegacyGuestTask) { throw 'Legacy Guest Tool task removal was not confirmed. Its script was retained.' }
    Assert-LegacyGuestPayload
    if (Test-Path -LiteralPath $legacyScript -PathType Leaf) { Remove-Item -LiteralPath $legacyScript -Force }
    if ((Test-Path -LiteralPath $legacyDir -PathType Container) -and
        @(Get-ChildItem -LiteralPath $legacyDir -Force).Count -eq 0) { Remove-Item -LiteralPath $legacyDir }
}
Write-Host 'Guest service removed. Exchanged files remain in ProgramData\NanaBox Guest Exchange.'
