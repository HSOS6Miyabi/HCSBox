#requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$sourcePath=Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemNamespace.ps1'
$source=[IO.File]::ReadAllText((Resolve-Path $sourcePath))
$tokens=$null;$errors=$null
[void][Management.Automation.Language.Parser]::ParseInput($source,[ref]$tokens,[ref]$errors)
if($errors.Count){throw $errors[0].Message}
$native=[regex]::Match($source,"Add-Type -TypeDefinition @'\r?\n(?<code>.*?)\r?\n'@",[Text.RegularExpressions.RegexOptions]::Singleline)
if(-not $native.Success){throw 'Production native registry helper not found.'}
if(-not ('NanaBoxNamespaceRegistryCreation' -as [type])){Add-Type -TypeDefinition $native.Groups['code'].Value}
if(-not ('NanaBoxFixtureRegistryMutation' -as [type])){
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NanaBoxFixtureRegistryMutation {
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    static extern int RegRenameKey(IntPtr key,string oldName,string newName);
    public static void Rename(Microsoft.Win32.RegistryKey parent,string oldName,string newName) {
        int status=RegRenameKey(parent.Handle.DangerousGetHandle(),oldName,newName);
        if(status!=0)throw new System.ComponentModel.Win32Exception(status,"Isolated HKCU fixture rename failed");
    }
}
'@
}
$basePath='Software\NanaBox-NativeIdentity-' + [guid]::NewGuid().ToString('N')
$fixtureRoot=$null;$handles=[Collections.Generic.List[IDisposable]]::new();$watches=[Collections.Generic.List[object]]::new()
$checks=0;$failures=0
function Check([bool]$condition,[string]$label){$script:checks++;if(-not $condition){$script:failures++;Write-Output "FAIL: $label"}}
function Reject([scriptblock]$action,[string]$label){$rejected=$false;try{& $action}catch{$rejected=$true};Check $rejected $label}
function Add-Watch([string]$path){$watch=[NanaBoxNamespaceRegistryCreation]::WatchParent($fixtureRoot,$path);$watches.Add($watch);return $watch}
function Add-Container([string]$name,[string]$target){$container=$fixtureRoot.CreateSubKey($name);$handles.Add($container);$leaf=$container.CreateSubKey($target);$leaf.Dispose()}
try{
    $fixtureRoot=[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($basePath,[Microsoft.Win32.RegistryKeyPermissionCheck]::ReadWriteSubTree)
    if(-not $fixtureRoot){throw 'Could not create isolated HKCU fixture root.'}

    Add-Container 'unchanged' 'target'
    $unchanged=Add-Watch 'unchanged'
    $same1=[NanaBoxNamespaceRegistryCreation]::OpenExact($unchanged.Key,'target',$false);$handles.Add($same1)
    $same2=[NanaBoxNamespaceRegistryCreation]::OpenExact($unchanged.Key,'target',$false);$handles.Add($same2)
    [NanaBoxNamespaceRegistryCreation]::RequireSame($same1,$same2)
    $unchanged.RequireUnchanged()
    Check $true 'two opens of the same unchanged HKCU key pass production checks and NAME watcher'
    Reject { [NanaBoxNamespaceRegistryCreation]::RequireLivePath($same1,([NanaBoxNamespaceRegistryCreation]::LiveName($same1)+'\suffix')) } 'wrong exact native path is rejected'

    Add-Container 'rename' 'target'
    $renameWatch=Add-Watch 'rename'
    $renamedOld=[NanaBoxNamespaceRegistryCreation]::OpenExact($renameWatch.Key,'target',$false);$handles.Add($renamedOld)
    $oldName=[NanaBoxNamespaceRegistryCreation]::LiveName($renamedOld)
    $renamed='renamed-' + [guid]::NewGuid().ToString('N')
    [NanaBoxFixtureRegistryMutation]::Rename($renameWatch.Key,'target',$renamed)
    Check (($renameWatch.Key.GetSubKeyNames() -contains $renamed) -and -not ($renameWatch.Key.GetSubKeyNames() -contains 'target')) 'RegRenameKey really changed the HKCU child name'
    Reject { $renameWatch.RequireUnchanged() } 'NAME notification rejects a renamed child'
    Reject { $renameWatch.RequireUnchanged() } 'NAME notification remains sticky after a rejected check'
    Reject { [NanaBoxNamespaceRegistryCreation]::RequireLivePath($renamedOld,$oldName) } 'BasicName-backed path check rejects a renamed pinned handle'

    Add-Container 'rename-replace' 'target'
    $replaceWatch=Add-Watch 'rename-replace'
    $replaceOld=[NanaBoxNamespaceRegistryCreation]::OpenExact($replaceWatch.Key,'target',$false);$handles.Add($replaceOld)
    $replacementName='moved-' + [guid]::NewGuid().ToString('N')
    [NanaBoxFixtureRegistryMutation]::Rename($replaceWatch.Key,'target',$replacementName)
    $replacement=$replaceWatch.Key.CreateSubKey('target');$handles.Add($replacement)
    $replacementNew=[NanaBoxNamespaceRegistryCreation]::OpenExact($replaceWatch.Key,'target',$false);$handles.Add($replacementNew)
    Reject { $replaceWatch.RequireUnchanged() } 'NAME notification rejects rename followed by replacement at old path'
    Reject { [NanaBoxNamespaceRegistryCreation]::RequireSame($replaceOld,$replacementNew) } 'renamed old key and replacement key fail production consistency check'

    Add-Container 'delete-recreate' 'target'
    $deleteWatch=Add-Watch 'delete-recreate'
    $deleteWatch.Key.DeleteSubKey('target')
    $recreated=$deleteWatch.Key.CreateSubKey('target');$handles.Add($recreated)
    Reject { $deleteWatch.RequireUnchanged() } 'NAME notification rejects delete and recreate at the same child path'

    Write-Output "GuestFilesystem production native identity checks=$checks failures=$failures (isolated HKCU only)."
}finally{
    foreach($watch in $watches){try{$watch.Dispose()}catch{}}
    foreach($handle in $handles){try{$handle.Dispose()}catch{}}
    if($fixtureRoot){$fixtureRoot.Dispose()}
    $probe=[Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($basePath)
    if($probe){$probe.Dispose();[Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($basePath,$false)}
}
if($failures){exit 1}
