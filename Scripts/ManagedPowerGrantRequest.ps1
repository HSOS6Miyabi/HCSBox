# Request/receipt helpers for ManageHCSBoxPowerGrants.ps1.
function New-ManagedPowerGrantRequest {
    param(
        [ValidateSet('Discover','Show','Set','Revoke')][string]$Action,
        [guid]$MachineId, [string]$ServiceName, [string]$Root,
        [string]$SubjectSid, [uint64]$ExpectedRevision, [string]$Permission,
        [string]$ExpiresAt, [DateTimeOffset]$Now = [DateTimeOffset]::UtcNow
    )
    if ($Action -eq 'Discover') { return @{Action='Discover'} }
    if ($MachineId -eq [guid]::Empty -or [string]::IsNullOrWhiteSpace($ServiceName) -or
        $ServiceName.IndexOf([char]0) -ge 0 -or $Root -notmatch '^[A-Za-z]:[\\/]' -or
        $Root.IndexOf([char]0) -ge 0) { throw 'Select an exact machine ID, service name and absolute local service root from Discover.' }
    $request = @{Id=$MachineId.ToString('D'); Root=$Root; ServiceName=$ServiceName}
    if ($Action -eq 'Show') {
        $request.Action = 'ManagedPowerGrantRead'
        return $request
    }
    # Pass the explicitly selected account SID unchanged. No command output,
    # desktop session or elevated token is a substitute for account selection.
    if ($SubjectSid -cnotmatch '^S-1-(?:0|[1-9][0-9]*)(?:-(?:0|[1-9][0-9]*)){1,15}$' -or $SubjectSid.Length -gt 184) {
        throw 'Supply the canonical account SID shown in the intended user account (whoami /user).'
    }
    if ($ExpectedRevision -eq [uint64]::MaxValue) { throw 'The grant revision cannot be advanced.' }
    $request.SubjectSid = $SubjectSid
    $request.ExpectedRevision = $ExpectedRevision
    if ($Action -eq 'Revoke') {
        $request.Action = 'ManagedPowerGrantRevoke'
        return $request
    }
    if ($Permission -cnotin @('Start','Stop','StartAndStop')) { throw 'Select Start, Stop or StartAndStop.' }
    if ($ExpiresAt -notmatch '^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:Z|[+-]\d{2}:\d{2})$') {
        throw 'Use an expiry with an explicit time zone, e.g. 2027-01-10T18:00:00Z.'
    }
    $expires = [DateTimeOffset]::Parse($ExpiresAt, [Globalization.CultureInfo]::InvariantCulture)
    $duration = $expires.ToUnixTimeSeconds() - $Now.ToUnixTimeSeconds()
    if ($duration -le 0 -or $duration -gt 90 * 24 * 60 * 60) {
        throw 'The expiry must be in the future and within 90 days.'
    }
    $request.Action = 'ManagedPowerGrantSet'
    $request.ExpiresUnix = [uint64]$expires.ToUnixTimeSeconds()
    $request.AllowStart = $Permission -cin @('Start','StartAndStop')
    $request.AllowStop = $Permission -cin @('Stop','StartAndStop')
    return $request
}

function ConvertTo-ManagedPowerGrantView {
    param([hashtable]$Request, $Reply, [DateTimeOffset]$Now = [DateTimeOffset]::UtcNow)
    $replyId = [guid]::Empty
    if (![guid]::TryParse([string]$Reply.Id, [ref]$replyId) -or $replyId -ne [guid]$Request.Id -or $null -eq $Reply.Policy -or
        !$Reply.Policy.Contains('Revision') -or !$Reply.Policy.Contains('Grants')) {
        throw 'The native reply did not identify the selected VM and grant policy.'
    }
    if ($Reply.Policy.Revision -isnot [long] -and $Reply.Policy.Revision -isnot [int] -and
        $Reply.Policy.Revision -isnot [uint64] -and $Reply.Policy.Revision -isnot [bigint]) {
        throw 'The native reply did not return an integer grant revision.'
    }
    $revision = [uint64]$Reply.Policy.Revision
    if ($Request.ContainsKey('ExpectedRevision') -and $revision -ne ([uint64]$Request.ExpectedRevision + 1)) {
        throw 'The native reply did not acknowledge exactly the next policy revision. Read the current policy before trying again.'
    }
    if ($Request.ContainsKey('SubjectSid')) {
        $matching = @($Reply.Policy.Grants | Where-Object { $_.Sid -ceq $Request.SubjectSid })
        if ($Request.Action -eq 'ManagedPowerGrantSet') {
            if ($matching.Count -ne 1 -or $matching[0].Start -ne $Request.AllowStart -or
                $matching[0].Stop -ne $Request.AllowStop -or $matching[0].ExpiresUnix -ne $Request.ExpiresUnix) {
                throw 'The native reply did not confirm the exact requested grant. Read current policy before trying again.'
            }
        } elseif ($Request.Action -eq 'ManagedPowerGrantRevoke' -and $matching.Count) {
            throw 'The native reply still reports the selected grant. Read current policy before trying again.'
        }
    }
    $time = $Now.ToUnixTimeSeconds()
    $grants = @(
        foreach ($grant in $Reply.Policy.Grants) {
            $expiry = [DateTimeOffset]::FromUnixTimeSeconds([long]$grant.ExpiresUnix)
            [pscustomobject]@{
                SubjectSid=$grant.Sid
                AllowStart=$grant.Start
                AllowStop=$grant.Stop
                ExpiresUtc=$expiry.ToString('yyyy-MM-ddTHH:mm:ssZ')
                IsExpired=($grant.ExpiresUnix -le $time)
            }
        }
    )
    [pscustomobject]@{MachineId=$Request.Id; ServiceName=$Request.ServiceName; Root=$Request.Root; Revision=$revision; Grants=$grants}
}
