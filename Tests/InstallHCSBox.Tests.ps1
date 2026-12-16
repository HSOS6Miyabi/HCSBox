# No elevation, registry, COM, service, existing deployment or VM is used.
$ErrorActionPreference='Stop'
$installer=Join-Path (Split-Path -Parent $PSScriptRoot) 'InstallHCSBox.ps1'
$tokens=$null; $errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile($installer,[ref]$tokens,[ref]$errors)
if ($errors.Count) { throw ($errors | Out-String) }
foreach ($function in $ast.EndBlock.Statements | Where-Object { $_ -is [Management.Automation.Language.FunctionDefinitionAst] }) {
    . ([scriptblock]::Create($function.Extent.Text))
}
$uninstallTokens=$null; $uninstallErrors=$null
[void][Management.Automation.Language.Parser]::ParseInput((Get-HcsVersionUninstaller),[ref]$uninstallTokens,[ref]$uninstallErrors)
if ($uninstallErrors.Count) { throw ($uninstallErrors | Out-String) }
$checks=0
function Check([bool]$Value,[string]$Message) {
    $script:checks++
    if (-not $Value) { throw "FAIL: $Message" }
}
function Fails([scriptblock]$Body,[string]$Message) {
    $threw=$false
    try { & $Body | Out-Null } catch { $threw=$true }
    Check $threw $Message
}
function New-Package([string]$Path,[string]$Tag) {
    [IO.Directory]::CreateDirectory($Path)|Out-Null
    $files=@()
    foreach ($name in @('NanaBox.exe','resources.pri','valid.dll')) {
        $bytes=[Text.Encoding]::UTF8.GetBytes("$Tag/$name")
        [IO.File]::WriteAllBytes((Join-Path $Path $name),$bytes)
        $files+=@{Name=$name;Size=$bytes.Length;SHA256=(Get-HcsSha $bytes)}
    }
    $json=ConvertTo-Json -Depth 6 @{Version=1;Architecture='x64';Files=$files}
    [IO.File]::WriteAllText((Join-Path $Path 'package.json'),$json,[Text.UTF8Encoding]::new($false))
}
$temporary=Join-Path ([IO.Path]::GetTempPath()) ('hcs-host-installer-fixture-'+[Guid]::NewGuid().ToString('N'))
[IO.Directory]::CreateDirectory($temporary)|Out-Null
try {
    $packages=Join-Path $temporary 'packages'
    $releases=Join-Path $temporary 'Releases'
    [IO.Directory]::CreateDirectory($releases)|Out-Null
    $p1=Join-Path $packages 'first'; New-Package $p1 'old'
    $uninstall=[Text.Encoding]::ASCII.GetBytes('# fixture uninstaller')
    $old=Publish-HcsRelease $p1 $releases $uninstall
    Check (([IO.Path]::GetFileName($old) -cmatch '^[0-9a-f]{64}$') -and (Get-HcsNode $old $true)) 'verified first release'
    Check ((Publish-HcsRelease $p1 $releases $uninstall) -ceq $old) 'same manifest and installer reuse exact immutable version'
    $oldExe=Join-Path $old 'NanaBox.exe'
    $oldLease=[IO.File]::Open($oldExe,'Open','Read','Read')
    try {
        $p2=Join-Path $packages 'second'; New-Package $p2 'new'
        $new=Publish-HcsRelease $p2 $releases $uninstall
        Check ($new -cne $old) 'new release does not replace used version path'
        Check (([IO.File]::ReadAllText($oldExe) -ceq 'old/NanaBox.exe') -and ([IO.File]::ReadAllText((Join-Path $new 'NanaBox.exe')) -ceq 'new/NanaBox.exe')) 'both versions retain their bytes'
        $p3=Join-Path $packages 'bad'; New-Package $p3 'bad'
        [IO.File]::WriteAllText((Join-Path $p3 'valid.dll'),'bad/valid.DLL')
        Fails { Publish-HcsRelease $p3 $releases $uninstall } 'later payload checksum failure aborts publication'
        Check (@([IO.Directory]::EnumerateFileSystemEntries($releases)).Count -eq 2) 'invalid stage cleaned, untouched releases remain'
        $manifestPath=Join-Path $p3 'package.json'
        $manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
        $manifest.Files[2].Name='..'
        [IO.File]::WriteAllText($manifestPath,(ConvertTo-Json -InputObject $manifest -Depth 6))
        Fails { Get-HcsPackage $p3 } 'non-leaf name refused'
        $manifest.Files[2].Name='Uninstall-HCSBox.ps1'
        [IO.File]::WriteAllText($manifestPath,(ConvertTo-Json -InputObject $manifest -Depth 6))
        Fails { Get-HcsPackage $p3 } 'payload may not overwrite generated uninstaller'
        $manifest.Files[2].Name='NANABOX.EXE'
        [IO.File]::WriteAllText($manifestPath,(ConvertTo-Json -InputObject $manifest -Depth 6))
        Fails { Get-HcsPackage $p3 } 'case-alias duplicate refused'
        $extra=Join-Path $new 'unexpected.dll'
        [IO.File]::WriteAllText($extra,'extra')
        Fails { Publish-HcsRelease $p2 $releases $uninstall } 'pre-existing immutable directory with extra bytes is not adopted'
        [IO.File]::Delete($extra)
    } finally { $oldLease.Dispose() }

    # Recognition of deployed shortcut intent is separate from recovery.
    $root = $temporary
    $ownedLink = [pscustomobject]@{ TargetPath=$oldExe; Arguments=''; WorkingDirectory=$old }
    Check (Test-HcsShortcutOwnership $ownedLink $root 'L:Desktop') 'standard manager shortcut still qualifies for upgrade'
    Check (Test-HcsShortcutOwnership $ownedLink $root 'L:Programs') 'standard Start Menu shortcut still qualifies'
    Check (-not (Test-HcsShortcutOwnership $ownedLink $root 'L:Authorized')) 'manager shortcut cannot be adopted as restricted launch'
    $ownedLink.Arguments='--authorized-guests'
    Check (Test-HcsShortcutOwnership $ownedLink $root 'L:Authorized') 'authorized shortcut keeps exactly the restricted action'
    Check (-not (Test-HcsShortcutOwnership $ownedLink $root 'L:Desktop')) 'restricted launch cannot be adopted as the manager shortcut'
    $ownedLink.Arguments=''
    $ownedLink.WorkingDirectory=$temporary
    Check (-not (Test-HcsShortcutOwnership $ownedLink $root 'L:Desktop')) 'same binary with custom working folder is not installer-owned'
    $ownedLink.TargetPath=Join-Path $root 'NanaBox.exe'
    Check (Test-HcsShortcutOwnership $ownedLink $root 'L:Desktop') 'legacy flat install used this exact shortcut shape'
    $ownedLink.TargetPath=Join-Path (Join-Path $root 'Unrelated') 'NanaBox.exe'
    Check (-not (Test-HcsShortcutOwnership $ownedLink $root 'L:Desktop')) 'same filename outside managed layout is not adopted'

    $linkPath=Join-Path $temporary 'mock.lnk'
    $oldLink=[Text.Encoding]::ASCII.GetBytes('old customized link')
    $newLink=[Text.Encoding]::ASCII.GetBytes('new manager link')
    $oldState='B:'+[Convert]::ToBase64String($oldLink)
    $newState='B:'+[Convert]::ToBase64String($newLink)
    [IO.File]::WriteAllBytes($linkPath,$oldLink)
    $ownedLink.TargetPath=$oldExe; $ownedLink.WorkingDirectory=$old
    $ownedLink.Arguments='--Connect "C:\VMs\existing.7b"'
    $mockShell=[pscustomobject]@{ Shortcut=$ownedLink; Opens=0 }
    $mockShell | Add-Member -MemberType ScriptMethod -Name CreateShortcut -Value {
        param($path)
        $this.Opens++
        return $this.Shortcut
    }
    $linkIO=[pscustomobject]@{ Writes=0 }
    $readLink={
        param([string]$Key,[bool]$Adopt=$false)
        Get-HcsShortcutState $linkPath $root $Key $mockShell $Adopt
    }
    $writeLink={
        param([string]$Key,[string]$State)
        $linkIO.Writes++
        [IO.File]::WriteAllBytes($linkPath,[Convert]::FromBase64String($State.Substring(2)))
    }
    $linkJournal=Join-Path $temporary 'mock-shortcut-activation.json'
    $desiredLink=[ordered]@{'L:Desktop'=$newState}
    Fails { Set-HcsActivation $linkJournal 'owner-shortcut' $desiredLink $readLink $writeLink } 'same-target custom VM shortcut rejects cutover'
    Check ($linkIO.Writes -eq 0 -and -not [IO.File]::Exists($linkJournal)) 'rejection precedes activation receipt and mutation'
    Check ((& $readLink 'L:Desktop') -ceq $oldState -and $mockShell.Opens -eq 1) 'exact custom bytes are preserved; only planning invokes COM'
    Save-HcsActivation $linkJournal ([pscustomobject]@{Version=1;Scope='owner-shortcut';Phase='Prepared';Attempted=0;Slots=@(
        [pscustomobject]@{Key='L:Desktop';Before=$oldState;Desired=$newState}
    )})
    [IO.File]::WriteAllBytes($linkPath,$newLink)
    Repair-HcsActivation $linkJournal 'owner-shortcut' @('L:Desktop') $readLink $writeLink
    Check ((& $readLink 'L:Desktop') -ceq $oldState -and $linkIO.Writes -eq 1 -and $mockShell.Opens -eq 1) 'previous journal can restore custom bytes without readopting the link'
    Check (-not [IO.File]::Exists($linkJournal)) 'verified recovery clears old activation receipt'
    Fails { Set-HcsActivation $linkJournal 'owner-shortcut' $desiredLink $readLink $writeLink } 'previous rollback does not authorize new replacement'

    # Stage and verify a shortcut using a mock WScript.Shell and an ordinary file.
    $render=[pscustomobject]@{ Target=$oldExe; Folder=$old; Arguments='--authorized-guests'; Opens=0 }
    $render | Add-Member -MemberType ScriptMethod -Name CreateShortcut -Value {
        param([string]$Path)
        $this.Opens++
        if ($this.Opens -gt 1) {
            return [pscustomobject]@{TargetPath=$this.Target;WorkingDirectory=$this.Folder;Arguments=$this.Arguments}
        }
        $link=[pscustomobject]@{Path=$Path;TargetPath='';WorkingDirectory='';IconLocation='';Arguments='';Description=''}
        $link | Add-Member -MemberType ScriptMethod -Name Save -Value {
            [IO.File]::WriteAllText($this.Path,'synthetic shortcut payload')
        }
        return $link
    }
    $rendered=New-HcsShortcutBytes $root $old 'L:Authorized' $render
    Check ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($rendered)) -ceq 'synthetic shortcut payload') 'staged authorized target, folder and restriction verify together'
    $render.Opens=0; $render.Folder=$temporary
    Fails { New-HcsShortcutBytes $root $old 'L:Authorized' $render } 'wrong reopened working folder prevents publication'
    $render.Opens=0; $render.Folder=$old; $render.Arguments=''
    Fails { New-HcsShortcutBytes $root $old 'L:Authorized' $render } 'lost restriction prevents publication'
    $render.Opens=0; $render.Arguments=$null
    Check ([bool](New-HcsShortcutBytes $root $old 'L:Desktop' $render)) 'normal shortcut accepts an empty COM argument string as null'

    $journal=Join-Path $temporary 'pending.json'
    $before=[ordered]@{Desktop='old-one';Programs='old-two';Registry=$null}
    $desired=[ordered]@{Desktop='new-one';Programs='new-two';Registry='new-reg'}
    $state=@{Desktop='old-one';Programs='old-two';Registry=$null;Reject=$false}
    $read={param($k) $state[$k]}
    $write={
        param($k,$value)
        $state[$k]=$value
        if ($state.Reject -and $k -eq 'Registry' -and $value -ceq 'new-reg') { throw 'simulated failure after side effect' }
    }
    $keys=[string[]]@($desired.Keys)
    $state.Reject=$true
    Fails { Set-HcsActivation $journal 'owner-a' $desired $read $write } 'registry write failure surfaced'
    Check (($state.Desktop -ceq $before.Desktop) -and ($state.Programs -ceq $before.Programs) -and $null -eq $state.Registry) 'rollback reconciled both shortcuts and partly written registration'
    Check (-not [IO.File]::Exists($journal)) 'successful rollback clears pending receipt'
    $state.Reject=$false
    Set-HcsActivation $journal 'owner-a' $desired $read $write
    Check (($state.Desktop -ceq $desired.Desktop) -and ($state.Programs -ceq $desired.Programs) -and ($state.Registry -ceq $desired.Registry)) 'complete cutover commits exact readback'
    Check (-not [IO.File]::Exists($journal)) 'verified commit clears pending receipt'
    $r=[pscustomobject]@{Version=1;Scope='owner-a';Phase='Prepared';Attempted=1;Slots=@(
        foreach ($k in $keys) { [pscustomobject]@{Key=$k;Before=$before[$k];Desired=$desired[$k]} }
    )}
    Save-HcsActivation $journal $r
    $state.Programs='foreign-edit'
    Fails { Repair-HcsActivation $journal 'owner-a' $keys $read $write } 'outside concurrent edit is not overwritten'
    Check ($state.Desktop -ceq $desired.Desktop -and [IO.File]::Exists($journal)) 'conflict detected before restoring another slot; evidence kept'
    $state.Programs=$desired.Programs
    Fails { Repair-HcsActivation $journal 'owner-b' $keys $read $write } 'another installer principal cannot replay pending writes'
    $state.Registry='unattempted-independent-value'
    Repair-HcsActivation $journal 'owner-a' $keys $read $write
    Check (($state.Desktop -ceq $before.Desktop) -and ($state.Programs -ceq $before.Programs) -and
        ($state.Registry -ceq 'unattempted-independent-value')) 'owner-loss only restores slots previously journaled as attempted'
    $r.Phase='Committed';$r.Attempted=2
    foreach ($k in $keys) { $state[$k]=$desired[$k] }
    Save-HcsActivation $journal $r
    Repair-HcsActivation $journal 'owner-a' $keys $read $write
    Check ($state.Desktop -ceq 'new-one' -and -not [IO.File]::Exists($journal)) 'acknowledged commit reconciles forward, never rolls back'
    Save-HcsActivation $journal $r
    $state.Desktop='changed-after-commit'
    Fails { Repair-HcsActivation $journal 'owner-a' $keys $read $write } 'committed journal with later changed readback stays retained'
    Check ($state.Desktop -ceq 'changed-after-commit' -and [IO.File]::Exists($journal)) 'committed conflict is not silently replaced'
    [IO.File]::Delete($journal)
    $r.Attempted=3
    Save-HcsActivation $journal $r
    Fails { Read-HcsActivation $journal 'owner-a' $keys } 'out-of-range attempt rejected'
    [IO.File]::Delete($journal)
    Check ((Get-HcsVersionUninstaller) -notmatch 'DSM') 'generated uninstall does not reference unrelated profiles'
} finally { [IO.Directory]::Delete($temporary,$true) }

# Syntax-compile the production P/Invoke methods without calling native code.
$src=Get-Content -LiteralPath $installer -Raw
$native=[regex]::Match($src,"(?s)Add-Type -TypeDefinition @'\r?\n(.*?)\r?\n'@")
if (-not $native.Success) { throw 'Missing installer native declaration.' }
Add-Type -TypeDefinition $native.Groups[1].Value
Write-Output "$checks host package and activation checks passed."
