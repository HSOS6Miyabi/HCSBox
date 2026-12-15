#Requires -Version 7.0
# No elevated token, HCSBox binary, service or VM is used.
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'Scripts/ManagedPowerGrantRequest.ps1')
function Assert([bool]$Condition, [string]$Message) { if (!$Condition) { throw $Message } }
function Assert-Throws([scriptblock]$Action) {
    try { $null = & $Action } catch { return }
    throw 'Expected the request or response to be rejected.'
}

$common = @{MachineId=[guid]'fc4ec006-5edd-4f46-a13a-062d135fde45';ServiceName='NanaBox.Test';Root='C:\Test Root'}
$subject = 'S-1-5-21-1-2-3-1000'
$time = [DateTimeOffset]::Parse('2027-01-01T00:00:00Z')
$discovery = New-ManagedPowerGrantRequest -Action Discover
Assert ($discovery.Count -eq 1 -and $discovery.Action -eq 'Discover') 'Discovery had a mutation or selection.'
$read = New-ManagedPowerGrantRequest -Action Show @common
Assert ($read.Count -eq 4 -and $read.Action -eq 'ManagedPowerGrantRead' -and $read.Id -ceq "$($common.MachineId)") 'Read was not VM-bound.'
$grant = New-ManagedPowerGrantRequest -Action Set @common -SubjectSid $subject -ExpectedRevision 4 -Permission Stop -ExpiresAt '2027-01-02T03:00:00+03:00' -Now $time
Assert ($grant.Count -eq 9 -and $grant.Action -eq 'ManagedPowerGrantSet' -and $grant.SubjectSid -ceq $subject -and $grant.ExpectedRevision -eq 4 -and !$grant.AllowStart -and $grant.AllowStop -and $grant.ExpiresUnix -eq ($time.ToUnixTimeSeconds() + 86400)) 'Set broadened permissions, lost identity, changed revision or misread the absolute expiry.'
$revoke = New-ManagedPowerGrantRequest -Action Revoke @common -SubjectSid $subject -ExpectedRevision 5
Assert ($revoke.Count -eq 6 -and $revoke.Action -eq 'ManagedPowerGrantRevoke' -and !$revoke.ContainsKey('ExpiresUnix')) 'Revoke included grant fields.'
Assert-Throws { New-ManagedPowerGrantRequest -Action Set @common -SubjectSid 'not-a-sid' -ExpectedRevision 4 -Permission Start -ExpiresAt '2027-01-02T00:00:00Z' -Now $time }
Assert-Throws { New-ManagedPowerGrantRequest -Action Set @common -SubjectSid $subject -ExpectedRevision 4 -Permission Start -ExpiresAt '2027-01-02T00:00:00' -Now $time }
Assert-Throws { New-ManagedPowerGrantRequest -Action Set @common -SubjectSid $subject -ExpectedRevision 4 -Permission Start -ExpiresAt '2027-05-01T00:00:00Z' -Now $time }
Assert-Throws { New-ManagedPowerGrantRequest -Action Set @common -SubjectSid $subject -ExpectedRevision 4 -ExpiresAt '2027-01-02T00:00:00Z' -Now $time }
Assert-Throws { New-ManagedPowerGrantRequest -Action Revoke @common -SubjectSid $subject -ExpectedRevision ([uint64]::MaxValue) }
$reply = @{Id=$grant.Id;Policy=@{Revision=5;Grants=@(@{Sid=$subject;Start=$false;Stop=$true;ExpiresUnix=$grant.ExpiresUnix})}}
$view = ConvertTo-ManagedPowerGrantView -Request $grant -Reply $reply -Now $time
Assert ($view.Revision -eq 5 -and $view.Grants.Count -eq 1 -and $view.Grants[0].ExpiresUtc -eq '2027-01-02T00:00:00Z' -and !$view.Grants[0].IsExpired) 'The receipt did not display the confirmed grant.'
$reply.Policy.Grants[0].Start = $true
Assert-Throws { ConvertTo-ManagedPowerGrantView -Request $grant -Reply $reply -Now $time }
$reply.Policy.Grants[0].Start = $false
$reply.Policy.Revision = 4
Assert-Throws { ConvertTo-ManagedPowerGrantView -Request $grant -Reply $reply -Now $time }
$reply.Policy.Revision = 5
$reply.Id = [guid]::NewGuid().ToString('D')
Assert-Throws { ConvertTo-ManagedPowerGrantView -Request $grant -Reply $reply -Now $time }

# Dispatch through the same public script without contacting a real executable.
$entry = Join-Path (Split-Path -Parent $PSScriptRoot) 'ManageHCSBoxPowerGrants.ps1'
& $entry -Executable (Join-Path $PSScriptRoot 'no-such-executable.exe') -Set @common -SubjectSid $subject -ExpectedRevision 4 -Permission Start -ExpiresAt ([DateTimeOffset]::UtcNow.AddDays(1).ToString('yyyy-MM-ddTHH:mm:ssZ')) -WhatIf
'Managed power grant CLI request and receipt tests passed.'
