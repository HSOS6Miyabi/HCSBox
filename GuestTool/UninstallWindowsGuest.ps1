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
$taskName = 'NanaBox Guest Network Service'
$task = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
if ($null -ne $task) {
    if ($task.State -eq 'Running') {
        Stop-ScheduledTask -TaskName $taskName
        $deadline = [DateTime]::UtcNow.AddSeconds(30)
        while ((Get-ScheduledTask -TaskName $taskName).State -eq 'Running') {
            if ([DateTime]::UtcNow -ge $deadline) { throw 'Guest service did not stop' }
            Start-Sleep -Milliseconds 200
        }
    }
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
}
$dir = Join-Path $env:ProgramFiles $taskName
if (Test-Path -LiteralPath $dir) {
    $item = Get-Item -LiteralPath $dir -Force
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unsafe installation directory: $dir"
    }
    $script = Join-Path $dir 'gns.py'
    if (Test-Path -LiteralPath $script) { Remove-Item -LiteralPath $script -Force }
    if (@(Get-ChildItem -LiteralPath $dir -Force).Count -eq 0) { Remove-Item -LiteralPath $dir }
}
Write-Host 'Guest service removed. Exchanged files remain in ProgramData\NanaBox Guest Exchange.'
