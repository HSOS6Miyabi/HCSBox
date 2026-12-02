#requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$sourcePath=Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemNamespace.ps1'
$source=[IO.File]::ReadAllText((Resolve-Path $sourcePath))
$tokens=$null;$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseInput($source,[ref]$tokens,[ref]$errors)
if($errors.Count){throw $errors[0].Message}
$definition=$ast.Find({param($node)$node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Assert-TrustedAcl'},$true)
if(-not $definition){throw 'Production Assert-TrustedAcl function not found.'}
Invoke-Expression $definition.Extent.Text

class MemoryRegistryKey {
    [string[]] GetValueNames(){return @()}
}
$trusted=@('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
$script:CurrentAcl=$null
function Get-Acl {param([string]$LiteralPath)return $script:CurrentAcl}
function Get-Item {param([string]$LiteralPath,[switch]$Force)return [MemoryRegistryKey]::new()}
$checks=0;$failures=0
function Check([bool]$condition,[string]$label){$script:checks++;if(-not $condition){$script:failures++;Write-Output "FAIL: $label"}}
function Expect-Reject([scriptblock]$action,[string]$label){$rejected=$false;try{& $action}catch{$rejected=$true};Check $rejected $label}

$sidSystem=[Security.Principal.SecurityIdentifier]::new('S-1-5-18')
$sidCreator=[Security.Principal.SecurityIdentifier]::new('S-1-3-0')
$sidUsers=[Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
$sidUntrusted=[Security.Principal.SecurityIdentifier]::new('S-1-5-21-111111111-222222222-333333333-1001')
$mutating=[Security.AccessControl.RegistryRights]::FullControl
$readOnly=[Security.AccessControl.RegistryRights]::ReadKey
function New-MemoryAcl([Security.Principal.SecurityIdentifier]$owner,[Security.Principal.SecurityIdentifier]$principal,[Security.AccessControl.RegistryRights]$rights,[bool]$inherited,[Security.AccessControl.InheritanceFlags]$inheritance=[Security.AccessControl.InheritanceFlags]::None){
    $security=[Security.AccessControl.RegistrySecurity]::new()
    $security.SetOwner($owner)
    $security.SetAccessRuleProtection($true,$false)
    # RegistryAccessRule models the ACE placed on this key. ContainerInherit
    # marks the CREATOR_OWNER template that will materialize as a concrete
    # trustee on a child key; no real registry inheritance is involved.
    $rule=[Security.AccessControl.RegistryAccessRule]::new($principal,$rights,$inheritance,[Security.AccessControl.PropagationFlags]::None,[Security.AccessControl.AccessControlType]::Allow)
    $security.AddAccessRule($rule)
    return $security
}

# Trusted owner plus inheritable CREATOR_OWNER template is accepted.
$script:CurrentAcl=New-MemoryAcl $sidSystem $sidCreator $mutating $true ([Security.AccessControl.InheritanceFlags]::ContainerInherit)
$templateRules=@($script:CurrentAcl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier]))
Check (($templateRules.Count -eq 1) -and ($templateRules[0].IdentityReference.Value -eq 'S-1-3-0') -and ($templateRules[0].InheritanceFlags -band [Security.AccessControl.InheritanceFlags]::ContainerInherit)) 'fixture contains a CREATOR_OWNER ContainerInherit ACE'
Assert-TrustedAcl 'HKLM:\MemoryFixture' -Registry
Check $true 'trusted owner with inherited CREATOR_OWNER template is accepted'

# CREATOR_OWNER without ContainerInherit is not treated as a template.
$script:CurrentAcl=New-MemoryAcl $sidSystem $sidCreator $mutating $false ([Security.AccessControl.InheritanceFlags]::None)
Expect-Reject {Assert-TrustedAcl 'HKLM:\MemoryFixture' -Registry} 'non-inheritable CREATOR_OWNER write ACE is rejected'

# A trusted DACL cannot excuse an untrusted actual owner.
$script:CurrentAcl=New-MemoryAcl $sidUntrusted $sidCreator $mutating $true ([Security.AccessControl.InheritanceFlags]::ContainerInherit)
Expect-Reject {Assert-TrustedAcl 'HKLM:\MemoryFixture' -Registry} 'untrusted registry owner is rejected'

# Ignore only the CREATOR_OWNER template; a concrete untrusted writer remains rejected.
$script:CurrentAcl=New-MemoryAcl $sidSystem $sidUntrusted $mutating $true ([Security.AccessControl.InheritanceFlags]::ContainerInherit)
$concreteRules=@($script:CurrentAcl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier]))
Check (($concreteRules.Count -eq 1) -and ($concreteRules[0].IdentityReference.Value -eq $sidUntrusted.Value)) 'fixture contains an actual concrete untrusted SID ACE'
Expect-Reject {Assert-TrustedAcl 'HKLM:\MemoryFixture' -Registry} 'concrete untrusted write SID is rejected'

# Read-only Users rights must not be mistaken for mutation rights.
$script:CurrentAcl=New-MemoryAcl $sidSystem $sidUsers $readOnly $false
Assert-TrustedAcl 'HKLM:\MemoryFixture' -Registry
Check $true 'BU ReadKey is accepted'

Write-Output "GuestFilesystem production RegistrySecurity ACL checks=$checks failures=$failures (in-memory descriptors only; no registry keys opened)."
if($failures){exit 1}
