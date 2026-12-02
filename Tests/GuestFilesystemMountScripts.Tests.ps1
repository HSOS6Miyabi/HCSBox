#requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$scripts=@(
    (Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemMount.ps1'),
    (Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemNamespace.ps1')
)
$parsed=@{};$parsedAsts=@{}
foreach($path in $scripts){
    $tokens=$null;$errors=$null
    $ast=[Management.Automation.Language.Parser]::ParseFile($path,[ref]$tokens,[ref]$errors)
    if($errors.Count){throw "PowerShell parse failed: $($errors[0].Message)"}
    $name=[IO.Path]::GetFileName($path)
    $parsed[$name]=[IO.File]::ReadAllText($path)
    $parsedAsts[$name]=$ast
}
$Checks=0;$Failures=0
function Check([object[]]$Arguments){
    $Condition=[bool]$Arguments[0];$Label=[string]$Arguments[1]
    $script:Checks++
    if(-not $Condition){$script:Failures++;Write-Error "FAIL: $Label" -ErrorAction Continue}
}
function Contains([string]$Text,[string]$Pattern){return [regex]::IsMatch($Text,$Pattern,[Text.RegularExpressions.RegexOptions]::Singleline)}
function Before([string]$Text,[string]$First,[string]$Second){$a=$Text.IndexOf($First,[StringComparison]::Ordinal);$b=$Text.IndexOf($Second,[StringComparison]::Ordinal);return $a-ge 0-and $b-gt $a}

$mount=$parsed['RegisterGuestFilesystemMount.ps1']
$namespace=$parsed['RegisterGuestFilesystemNamespace.ps1']
Check((Contains $mount '#requires -Version 7\.0\s*#requires -RunAsAdministrator'),'mount script requires PowerShell 7 and administrator token')
Check((Contains $mount 'if \(\$ManagedId -eq \[guid\]::Empty -or \$ProfileId -eq \[guid\]::Empty\)'),'empty managed/profile identifiers fail before filesystem work')
Check((Contains $mount 'if \(\$ServiceName -notmatch .*?-or \$ServiceName\.Length -gt 128\)'),'service name is restricted to NanaBox runtime names')
Check((Contains $mount '\^S-1-\(5-21\|12-1\)-'),'only individual account SID authorities are accepted')
Check((Before $mount 'Assert-ProtectedExecutable $FrontendExecutable' '$before = Read-ApprovedEntry') -and
      (Before $mount 'Assert-ProtectedExecutable $HostExecutable' '$before = Read-ApprovedEntry'),'both native executables are authenticated before protected catalog reads/child launch')
Check((Contains $mount '\$process\.Start\(\).*?\$process\.WaitForExit\(30000\).*?\$process\.Kill\(\).*?\$process\.WaitForExit\(5000\)'),'child timeout kills only the owned process and confirms exit')
Check((Contains $mount '\$start\.UseShellExecute = \$false.*?\$start\.CreateNoWindow = \$true.*?\$start\.WorkingDirectory = \[IO\.Path\]::GetDirectoryName\(\$Image\)'),'child uses no window, protected working directory, and explicit argv')
Check((Contains $mount '\$before = Read-ApprovedEntry.*?--hosted-register.*?\$after = Read-ApprovedEntry.*?\$before\.Revision -ne \$after\.Revision'),'registration is followed by a protected approval reread and revision comparison')
Check((Contains $mount 'Assert-ProtectedFile \$namespaceScript.*?FileShare\]::Read'),'namespace helper is ACL-pinned and opened without write/delete sharing')
Check((Contains $mount 'RetireProfile -ManagedId \$ManagedId -ProfileId \$ProfileId -UserSid \$UserSid'),'namespace rollback names the exact profile being retired')
Check((Contains $mount 'if \(\$Action -eq ''Retire''\).*?ContainsKey\(''ProfileId''\).*?--hosted-retire'),'retirement requires an explicit profile identity')
Check((Contains $mount 'Mounted=\$false'),'script result explicitly distinguishes registration from mounted state')

Check((Contains $namespace '#requires -Version 7\.0\s*#requires -RunAsAdministrator'),'namespace script requires PowerShell 7 and administrator token')
Check((Contains $namespace 'MutexAcl\]::Create\(\$false, .Global\\NanaBox\.GuestFilesystem\.Namespace\.Registry., \[ref\]\$created, \$mutexSecurity\).*?WaitOne\(30000\)'),'publish/retire uses a bounded global mutex')
Check((Contains $namespace 'catch \[Threading\.AbandonedMutexException\] \{ \$lockHeld = \$true \}'),'abandoned mutex ownership is recovered before protected operations')
Check((Contains $namespace 'if \(-not \$lockHeld\) \{ throw .*?no changes were made'),'mutex timeout fails closed before protected operations')
Check((Before $namespace 'if ([guid]$existing.Profile -ne $ProfileId)' 'Remove-Item -LiteralPath $key'),'retire compares the existing profile identity before removing its mapping')
Check((Contains $namespace 'Require-Owned \$mapping.*?Require-Owned \$key.*?\$existing = Get-ItemProperty -LiteralPath \$key.*?\[guid\]\$existing\.Profile -ne \$ProfileId'),'retire confirms mapping ownership and exact profile identity')
Check((Contains $namespace 'if \(\$old\.Profile -cne \$profileText -or \$old\.RuntimeService -cne \$RuntimeService\).*?Retire the previous namespace mapping'),'publish refuses to overwrite a mapping owned by another profile or runtime service')
$namespaceAst=$parsedAsts['RegisterGuestFilesystemNamespace.ps1']
foreach($name in @('Assert-HostedProfile','Write-ProfileValues')){
    $definition=$namespaceAst.Find({param($node)$node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name},$true)
    if(-not $definition){throw "Missing production namespace function $name."}
    Invoke-Expression $definition.Extent.Text
}
function Assert-TrustedAcl {param([string]$Path,[switch]$Registry)}
function Assert-ProtectedExecutable {param([string]$Path,[string]$Name);$script:ProtectedExecutableCalls.Add($Name)}
function Get-ItemProperty {
    param([string]$LiteralPath)
    if($LiteralPath -like '*Bootstrap.*'){return $script:MockBootstrap}
    if($LiteralPath -like '*Host.*'){return $script:MockHost}
    throw "Unexpected mocked catalog path: $LiteralPath"
}
if(-not ('NanaBoxProfileWriteRecordingKey' -as [type])){
    Add-Type -TypeDefinition @'
using System.Collections.Generic;
using Microsoft.Win32;
public sealed class NanaBoxProfileWriteRecordingKey {
    public List<string> Names { get; } = new List<string>();
    public List<object> Values { get; } = new List<object>();
    public List<RegistryValueKind> Kinds { get; } = new List<RegistryValueKind>();
    public void SetValue(string name,object value,RegistryValueKind kind) { Names.Add(name);Values.Add(value);Kinds.Add(kind); }
}
'@
}
$RuntimeService='NanaBox.Runtime.Test-Fixture'
$owner='NanaBox.GuestFilesystem.Namespace.v1'
$UserSid='S-1-5-21-111111111-222222222-333333333-1001'
$ProfileText=[guid]::NewGuid().ToString('D')
$ManagedText=[guid]::NewGuid().ToString('D')
$runtimeRoot='C:\Fixture\Runtime'
$bootstrapCommand="--guest-bootstrap $ProfileText $ManagedText --runtime-root `"$runtimeRoot`" --runtime-service `"$RuntimeService`" --owner-sid $UserSid --mount %1 --instance %2"
$hostCommand='--guest-broker-host '+$bootstrapCommand.Substring('--guest-bootstrap '.Length,$bootstrapCommand.Length-'--guest-bootstrap '.Length-' --mount %1 --instance %2'.Length)+' --bootstrap %1 --mount %2 --instance %3'
$script:MockBootstrap=[pscustomobject]@{NanaBoxOwner='NanaBox.GuestFilesystem.v1';RunAs='.';CommandLine=$bootstrapCommand;Executable='C:\Fixture\nanabox-plan9-winfsp.exe'}
$script:MockHost=[pscustomobject]@{NanaBoxOwner='NanaBox.GuestFilesystem.v1';RunAs='LocalSystem';CommandLine=$hostCommand;Executable='C:\Fixture\NanaBox.exe'}
$script:ProtectedExecutableCalls=[Collections.Generic.List[string]]::new()
Assert-HostedProfile $ProfileText $ManagedText
Check (($script:ProtectedExecutableCalls -join ',') -ceq 'nanabox-plan9-winfsp.exe,NanaBox.exe') 'production hosted-profile validator accepts exact owned Bootstrap/Host identity binding and checks both executable roles'
$savedBootstrapCommand=$script:MockBootstrap.CommandLine
$script:MockBootstrap.CommandLine=$savedBootstrapCommand.Replace($ManagedText,[guid]::NewGuid().ToString('D'))
$rejected=$false;try{Assert-HostedProfile $ProfileText $ManagedText}catch{$rejected=$true}
Check $rejected 'production hosted-profile validator rejects a Bootstrap command for another managed identity'
$script:MockBootstrap.CommandLine=$savedBootstrapCommand
$savedHostCommand=$script:MockHost.CommandLine
$script:MockHost.CommandLine='--guest-broker-host mismatched-binding --bootstrap %1 --mount %2 --instance %3'
$rejected=$false;try{Assert-HostedProfile $ProfileText $ManagedText}catch{$rejected=$true}
Check $rejected 'production hosted-profile validator rejects a Host/Bootstrap command mismatch'
$script:MockHost.CommandLine=$savedHostCommand
$script:MockBootstrap.RunAs='LocalSystem'
$rejected=$false;try{Assert-HostedProfile $ProfileText $ManagedText}catch{$rejected=$true}
Check $rejected 'production hosted-profile validator rejects a Bootstrap account other than the ordinary user'
$script:MockBootstrap.RunAs='.'
$recordingKey=[NanaBoxProfileWriteRecordingKey]::new()
Write-ProfileValues $recordingKey $ProfileText
Check (($recordingKey.Names -join ',') -ceq 'NanaBoxOwner,RuntimeService,Instance,Profile') 'production profile writer writes owner/service/instance before final Profile commit marker'
$exactWriterValues=($recordingKey.Values[0] -ceq $owner) -and ($recordingKey.Values[1] -ceq $RuntimeService) -and ($recordingKey.Values[3] -ceq $ProfileText)
Check($exactWriterValues,'production profile writer stores exact owner, runtime service, and profile values')
$allStringKinds=($recordingKey.Kinds.Count -eq 4) -and (@($recordingKey.Kinds|Where-Object{$_ -ne [Microsoft.Win32.RegistryValueKind]::String}).Count -eq 0)
Check($allStringKinds,'production profile writer uses REG_SZ for all four values')
Check((Contains $namespace 'finally\s*\{\s*if \(\$lockHeld\) \{ \$namespaceLock\.ReleaseMutex\(\) \}\s*\$namespaceLock\.Dispose\(\)'),'mutex is released and disposed in finally')
Check(-not(Contains $namespace 'New-ItemProperty -LiteralPath \$key -Name (?:Root|ServiceName|Command|Executable)'),'per-profile namespace mapping does not store caller-selected paths or commands')

Write-Output "GuestFilesystemMountScripts AST checks=$Checks failures=$Failures (no installer, registry, MPR, or VM operation was executed)."
if($Failures){exit 1}
