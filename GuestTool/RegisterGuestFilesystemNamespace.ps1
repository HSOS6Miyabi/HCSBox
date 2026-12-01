#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('InstallProvider','PublishProfile','RetireProfile','UninstallProvider')][string]$Action,
    [string]$ProviderDll,
    [string]$PackageManifest,
    [guid]$ManagedId,
    [guid]$ProfileId,
    [string]$UserSid,
    [ValidatePattern('^(NanaBox\.Runtime|NanaBox\.Runtime\.Test-[A-Za-z0-9.-]+)$')][ValidateLength(1,128)][string]$RuntimeService = 'NanaBox.Runtime'
)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Run this installer in native 64-bit PowerShell.' }
$owner = 'NanaBox.GuestFilesystem.Namespace.v1'
$service = 'HKLM:\SYSTEM\CurrentControlSet\Services\NanaBox.GuestFilesystem.Namespace'
$providerKey = "$service\NetworkProvider"
$mapping = 'HKLM:\SOFTWARE\NanaBox\GuestFilesystemNamespace'
$orderKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\NetworkProvider\Order'
$providerName = 'NanaBox.GuestFilesystem.Namespace'
$trusted = @('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')

function Assert-TrustedAcl([string]$Path,[switch]$Registry) {
    $acl = Get-Acl -LiteralPath $Path
    $ownerSid = $acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
    if ($ownerSid -notin $trusted) { throw "Installation object has an untrusted owner: $Path" }
    $mutation = if ($Registry) {
        [int][Security.AccessControl.RegistryRights]::WriteKey -bor [int][Security.AccessControl.RegistryRights]::Delete -bor
        [int][Security.AccessControl.RegistryRights]::ChangePermissions -bor [int][Security.AccessControl.RegistryRights]::TakeOwnership
    } else {
        [int][Security.AccessControl.FileSystemRights]::Write -bor [int][Security.AccessControl.FileSystemRights]::Delete -bor
        [int][Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles -bor
        [int][Security.AccessControl.FileSystemRights]::ChangePermissions -bor [int][Security.AccessControl.FileSystemRights]::TakeOwnership
    }
    foreach ($ace in $acl.Access) {
        if ($ace.AccessControlType -ne 'Allow' -or $ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) { continue }
        $sid = $ace.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value
        $rights = if ($Registry) { [int]$ace.RegistryRights } else { [int]$ace.FileSystemRights }
        if (($rights -band $mutation) -and $sid -notin $trusted) { throw "Installation object is writable by an untrusted principal: $Path" }
    }
    if ($Registry) {
        if ((Get-Item -LiteralPath $Path).GetValueNames() -contains 'SymbolicLinkValue') { throw 'Registry links are not allowed.' }
    } elseif ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Reparse points are not allowed in the provider installation.'
    }
}
# Apply the protected descriptor during native key creation, before publication.
if (-not ('NanaBoxNamespaceRegistryCreation' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
public static class NanaBoxNamespaceRegistryCreation {
    [StructLayout(LayoutKind.Sequential)]
    struct SecurityAttributes { public int Length; public IntPtr Descriptor; public int Inherit; }
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
    static extern bool ConvertStringSecurityDescriptorToSecurityDescriptorW(string text,uint revision,out IntPtr descriptor,out uint size);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    static extern int RegOpenKeyExW(IntPtr key,string path,uint options,uint access,out IntPtr result);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    static extern int RegCreateKeyExW(IntPtr key,string path,uint reserved,IntPtr cls,uint options,uint access,ref SecurityAttributes security,out IntPtr result,out uint disposition);
    [DllImport("advapi32.dll", ExactSpelling=true)] static extern int RegCloseKey(IntPtr key);
    [DllImport("kernel32.dll", ExactSpelling=true)] static extern IntPtr LocalFree(IntPtr memory);
    public static void Create(string parent,string leaf) {
        IntPtr parentKey=IntPtr.Zero,createdKey=IntPtr.Zero,descriptor=IntPtr.Zero;
        try {
            int error=RegOpenKeyExW(new IntPtr(unchecked((int)0x80000002)),parent,8,0x20104,out parentKey);
            if(error!=0)throw new Win32Exception(error,"Cannot open namespace key parent");
            uint size;
            if(!ConvertStringSecurityDescriptorToSecurityDescriptorW("O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)",1,out descriptor,out size))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            var security=new SecurityAttributes { Length=Marshal.SizeOf<SecurityAttributes>(), Descriptor=descriptor, Inherit=0 };
            uint disposition;
            error=RegCreateKeyExW(parentKey,leaf,0,IntPtr.Zero,0,0x2011f,ref security,out createdKey,out disposition);
            if(error!=0)throw new Win32Exception(error,"Cannot create protected namespace key");
            if(disposition!=1)throw new InvalidOperationException("Namespace key appeared during creation; no existing key was changed.");
        } finally {
            if(createdKey!=IntPtr.Zero)RegCloseKey(createdKey);
            if(parentKey!=IntPtr.Zero)RegCloseKey(parentKey);
            if(descriptor!=IntPtr.Zero)LocalFree(descriptor);
        }
    }
}
'@
}
function Protect-Key([string]$Path) {
    if (Test-Path -LiteralPath $Path) { Assert-TrustedAcl $Path -Registry; return }
    if (-not $Path.StartsWith('HKLM:\',[StringComparison]::OrdinalIgnoreCase)) { throw 'A native HKLM namespace key is required.' }
    $native = $Path.Substring(6)
    $separator = $native.LastIndexOf('\')
    if ($separator -lt 1 -or $separator -eq $native.Length - 1) { throw 'A namespace key with an existing parent is required.' }
    $parent = $native.Substring(0,$separator)
    Assert-TrustedAcl ('HKLM:\' + $parent) -Registry
    [NanaBoxNamespaceRegistryCreation]::Create($parent,$native.Substring($separator+1))
    Assert-TrustedAcl $Path -Registry
}
function Require-Owned([string]$Path) {
    Assert-TrustedAcl $Path -Registry
    if ((Get-ItemProperty -LiteralPath $Path -Name NanaBoxOwner).NanaBoxOwner -cne $owner) { throw 'Refusing a foreign namespace registration.' }
}
function Require-Identity {
    if ($ManagedId -eq [guid]::Empty -or $ProfileId -eq [guid]::Empty) { throw 'Select nonzero managed and expected profile identities.' }
    if ($UserSid -notmatch '^S-1-(5-21|12-1)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)-(0|[1-9][0-9]*)$') { throw 'Select an individual Windows account SID.' }
    $sid = [Security.Principal.SecurityIdentifier]::new($UserSid)
    # Resolve now; a misspelled/unresolvable SID is not a provisioning target.
    $null = $sid.Translate([Security.Principal.NTAccount])
}

# Serialize official publish/retire operations across elevated processes. The
# expected profile check and key removal must not race another provisioning run.
Add-Type -AssemblyName System.Threading.AccessControl
$mutexSecurity = [Security.AccessControl.MutexSecurity]::new()
$mutexSecurity.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)')
$created = $false
$namespaceLock = [Threading.MutexAcl]::Create($false, 'Global\NanaBox.GuestFilesystem.Namespace.Registry', [ref]$created, $mutexSecurity)
$lockHeld = $false
$namespaceStage = 'acquire namespace lock'
try {
    try { $lockHeld = $namespaceLock.WaitOne(30000) }
    catch [Threading.AbandonedMutexException] { $lockHeld = $true }
    if (-not $lockHeld) { throw 'Namespace registration is busy; no changes were made.' }
if ($Action -eq 'PublishProfile') {
    $namespaceStage = 'validate and publish protected profile'
    Require-Identity
    $profileText = $ProfileId.ToString('D')
    $managedText = $ManagedId.ToString('D')
    $class = "HKLM:\SOFTWARE\WOW6432Node\WinFsp\Services\NanaBox.GuestFiles.Bootstrap.$profileText"
    Assert-TrustedAcl $class -Registry
    $record = Get-ItemProperty -LiteralPath $class
    if ($record.NanaBoxOwner -cne 'NanaBox.GuestFilesystem.v1' -or $record.RunAs -cne '.') { throw 'An owned ordinary-user hosted profile must be provisioned first.' }
    $prefix = '--guest-bootstrap ' + $profileText + ' ' + $managedText + ' --runtime-root '
    $suffix = ' --runtime-service "' + $RuntimeService + '" --owner-sid ' + $UserSid + ' --mount %1 --instance %2'
    if (-not $record.CommandLine.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -or
        -not $record.CommandLine.EndsWith($suffix,[StringComparison]::Ordinal)) {
        throw 'The hosted profile must target this VM, account and selected runtime service.'
    }
    # This is published automatically by the hosted installer, not a writable
    # per-user executable/command-line configuration. No paths enter the map.
    Protect-Key 'HKLM:\SOFTWARE\NanaBox'
    Protect-Key $mapping
    $existingRoot = Get-ItemProperty -LiteralPath $mapping
    if ($existingRoot.PSObject.Properties.Name -contains 'NanaBoxOwner' -and $existingRoot.NanaBoxOwner -cne $owner) { throw 'Refusing a foreign namespace mapping root.' }
    New-ItemProperty -LiteralPath $mapping -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
    $userKey = "$mapping\$UserSid"
    Protect-Key $userKey
    $userRecord = Get-ItemProperty -LiteralPath $userKey
    if ($userRecord.PSObject.Properties.Name -contains 'NanaBoxOwner' -and $userRecord.NanaBoxOwner -cne $owner) { throw 'Refusing a foreign namespace account mapping.' }
    New-ItemProperty -LiteralPath $userKey -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
    $key = "$userKey\$managedText"
    if (Test-Path -LiteralPath $key) {
        Require-Owned $key
        $old = Get-ItemProperty -LiteralPath $key
        if ($old.Profile -cne $profileText -or $old.RuntimeService -cne $RuntimeService) { throw 'Retire the previous namespace mapping before replacing its hosted profile.' }
        Write-Output 'Namespace mapping is already published.'
        return
    }
    Protect-Key $key
    New-ItemProperty -LiteralPath $key -Name NanaBoxOwner -Value $owner -PropertyType String | Out-Null
    New-ItemProperty -LiteralPath $key -Name RuntimeService -Value $RuntimeService -PropertyType String | Out-Null
    # Publish Instance first and Profile last. Incomplete registration cannot
    # start a mount; repeated provisioning retains a single lifecycle identity.
    New-ItemProperty -LiteralPath $key -Name Instance -Value ([guid]::NewGuid().ToString('D')) -PropertyType String | Out-Null
    New-ItemProperty -LiteralPath $key -Name Profile -Value $profileText -PropertyType String | Out-Null
    Write-Output 'Namespace mapping published.'
    return
}
if ($Action -eq 'RetireProfile') {
    $namespaceStage = 'retire protected profile mapping'
    Require-Identity
    $key = "$mapping\$UserSid\$($ManagedId.ToString('D'))"
    if (-not (Test-Path -LiteralPath $key)) { return }
    Require-Owned $mapping
    Require-Owned $key
    $existing = Get-ItemProperty -LiteralPath $key
    if ([guid]$existing.Profile -ne $ProfileId) {
        throw 'Namespace mapping belongs to a different hosted profile; it was retained.'
    }
    # Close discovery-to-launch selection before the hosted installer retires
    # the actual profile using its existing normal unmount/busy checks.
    Remove-Item -LiteralPath $key
    Write-Output 'Namespace mapping retired; hosted profile lifecycle remains separate.'
    return
}
if ($Action -eq 'UninstallProvider') {
    $namespaceStage = 'unregister owned network provider'
    if (-not (Test-Path -LiteralPath $service)) { return }
    Require-Owned $service
    if (Test-Path -LiteralPath $providerKey) { Require-Owned $providerKey }
    $namespaceStage = 'remove owned provider order entry'
    $order = (Get-ItemProperty -LiteralPath $orderKey -Name ProviderOrder).ProviderOrder
    $entries = @($order -split ',' | Where-Object { $_ -and $_ -ine $providerName })
    Set-ItemProperty -LiteralPath $orderKey -Name ProviderOrder -Value ($entries -join ',')
    if (Test-Path -LiteralPath $providerKey) { Require-Owned $providerKey; Remove-Item -LiteralPath $providerKey }
    Remove-Item -LiteralPath $service
    # Explorer can still hold the module. Keep the protected binary and all
    # mappings; uninstalling discovery never deletes guest files or profiles.
    Write-Output 'Network provider unregistered. Sign out before removing the installed provider binary.'
    return
}

$namespaceStage = 'validate provider package and local type availability'
if (-not $ProviderDll -or -not $PackageManifest) { throw 'Supply the built provider DLL and its build manifest.' }
$ProviderDll = (Resolve-Path -LiteralPath $ProviderDll).Path
$package = Get-Content -LiteralPath $PackageManifest -Raw | ConvertFrom-Json
$nativeArchitecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
if ($package.Version -ne 1 -or $package.Architecture -cne $nativeArchitecture -or
    $package.Name -cne 'NanaBox.GuestFilesystem.NetworkProvider.dll' -or
    [uint64]$package.NetworkType -lt 65536 -or [uint64]$package.NetworkType -gt 4294901760 -or
    ([uint32]$package.NetworkType -band 0xffff) -ne 0 -or
    (Get-FileHash -LiteralPath $ProviderDll -Algorithm SHA256).Hash -cne $package.SHA256) {
    throw 'The native provider build manifest does not match this DLL and architecture.'
}
$installBase = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\GuestFilesystemNamespace'
# Immutable content-addressed leaves allow a fresh process to load a new build
# while an older Explorer still retains the old DLL. Never overwrite a loaded DLL.
$installRoot = Join-Path $installBase $package.SHA256
# Run outside provider callbacks: querying MPR from the NP DLL would reenter it.
# Reject an already loaded provider claiming this type before publishing any
# registry or filesystem changes. This is a local collision check, not evidence
# that a type was allocated by Microsoft or is globally unique.
if (-not ('NanaBoxNamespaceProviderTypes' -as [type])) {
    Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
using System.Text;
public static class NanaBoxNamespaceProviderTypes {
    [DllImport("mpr.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    public static extern uint WNetGetProviderNameW(uint type, StringBuilder name, ref uint length);
}
'@
}
$providerBuffer = [Text.StringBuilder]::new(32768)
[uint32]$providerCharacters = $providerBuffer.Capacity
$typeResult = [NanaBoxNamespaceProviderTypes]::WNetGetProviderNameW([uint32]$package.NetworkType,$providerBuffer,[ref]$providerCharacters)
if ($typeResult -eq 0) {
    if ($providerBuffer.ToString() -cne 'NanaBox Guest Files' -or -not (Test-Path -LiteralPath $service)) {
        throw 'Another loaded network provider claims the selected network type.'
    }
    Require-Owned $service
    Require-Owned $providerKey
    $existingProvider = Get-ItemProperty -LiteralPath $providerKey
    if ($existingProvider.ProviderPath -ine (Join-Path $installRoot $package.Name) -or
        $existingProvider.NanaBoxNetworkType -ne [uint32]$package.NetworkType) {
        throw 'The loaded network type does not match this owned provider registration.'
    }
} elseif ($typeResult -ne 1222) { # ERROR_NO_NETWORK: no provider for this type.
    throw "Cannot verify network provider type availability (Win32 $typeResult)."
}
$namespaceStage = 'validate existing provider ownership'
# Validate every existing registration before creating directories or copying a
# binary. A trusted ACL alone is not permission to replace a foreign provider.
if (Test-Path -LiteralPath $service) { Require-Owned $service }
if (Test-Path -LiteralPath $providerKey) {
    Require-Owned $providerKey
    if (-not (Test-Path -LiteralPath $service)) { throw 'A provider child without its owned service cannot be replaced.' }
    $registered = Get-ItemProperty -LiteralPath $providerKey
    if ($registered.ProviderPath -ine (Join-Path $installRoot $package.Name) -or
        $registered.NanaBoxNetworkType -ne [uint32]$package.NetworkType -or
        $registered.Name -cne 'NanaBox Guest Files') {
        throw 'Unregister the existing owned provider before changing its identity.'
    }
}
$namespaceStage = 'prepare protected provider installation'
$parent = Split-Path -Parent $installRoot
foreach ($directory in @([Environment]::GetFolderPath('ProgramFiles'),(Split-Path -Parent $installBase),$installBase,$installRoot)) {
    if (-not (Test-Path -LiteralPath $directory)) {
        New-Item -ItemType Directory -Path $directory | Out-Null
        $acl = [Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        Set-Acl -LiteralPath $directory -AclObject $acl
    }
    Assert-TrustedAcl $directory
}
$destination = Join-Path $installRoot $package.Name
$packageWitness = Join-Path $installRoot 'NanaBox.NamespacePackage.json'
function Assert-PackageWitness {
    Assert-TrustedAcl $packageWitness
    $record = Get-Content -LiteralPath $packageWitness -Raw | ConvertFrom-Json
    if (@($record.PSObject.Properties).Count -ne 4 -or $record.Version -ne 1 -or
        $record.Owner -cne $owner -or $record.Name -cne $package.Name -or $record.SHA256 -cne $package.SHA256) {
        throw 'The retained provider package has no matching installation witness.'
    }
}
if (Test-Path -LiteralPath $packageWitness) { Assert-PackageWitness }
if (Test-Path -LiteralPath $destination) {
    Assert-TrustedAcl $destination
    if (-not (Test-Path -LiteralPath $packageWitness)) { throw 'Refusing an existing provider binary without its package witness.' }
    Assert-PackageWitness
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -cne $package.SHA256) {
        throw 'Unregister the old provider and sign out before installing a different binary.'
    }
} else {
    # CreateNew avoids following an existing hard link or overwriting a file
    # selected by another process. The destination parent is already protected.
    $source = [IO.File]::OpenRead($ProviderDll)
    try {
        $target = [IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $source.CopyTo($target) } finally { $target.Dispose() }
    } finally { $source.Dispose() }
    Assert-TrustedAcl $destination
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -cne $package.SHA256) { throw 'The installed provider failed its integrity check.' }
}
if (-not (Test-Path -LiteralPath $packageWitness)) {
    $bytes = [Text.UTF8Encoding]::new($false).GetBytes((@{Version=1;Owner=$owner;Name=$package.Name;SHA256=$package.SHA256} | ConvertTo-Json -Compress))
    $witness = [IO.File]::Open($packageWitness,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try { $witness.Write($bytes,0,$bytes.Length); $witness.Flush($true) } finally { $witness.Dispose() }
    Assert-PackageWitness
}
$namespaceStage = 'create protected provider service key'
if (Test-Path -LiteralPath $service) { Require-Owned $service } else { Protect-Key $service }
New-ItemProperty -LiteralPath $service -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
$namespaceStage = 'publish protected provider metadata'
if (Test-Path -LiteralPath $providerKey) { Require-Owned $providerKey } else { Protect-Key $providerKey }
New-ItemProperty -LiteralPath $providerKey -Name NanaBoxOwner -Value $owner -PropertyType String -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name NanaBoxNetworkType -Value ([uint32]$package.NetworkType) -PropertyType DWord -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name Name -Value 'NanaBox Guest Files' -PropertyType String -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name ProviderPath -Value $destination -PropertyType ExpandString -Force | Out-Null
New-ItemProperty -LiteralPath $providerKey -Name Class -Value 1 -PropertyType DWord -Force | Out-Null
# Only this provider's order entry is added. No virtual switch, adapter, bridge,
# address, route, credential, service logon, or guest network is changed.
$namespaceStage = 'publish provider order entry'
$order = (Get-ItemProperty -LiteralPath $orderKey -Name ProviderOrder).ProviderOrder
$entries = @($order -split ',' | Where-Object { $_ -and $_ -ine $providerName })
Set-ItemProperty -LiteralPath $orderKey -Name ProviderOrder -Value ((@($providerName) + $entries) -join ',')
Write-Output 'Network provider installed. Sign out and back in to refresh Explorer provider discovery.'
} catch {
    throw [InvalidOperationException]::new("Namespace registration failed during '$namespaceStage' at script line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)", $_.Exception)
} finally {
    if ($lockHeld) { $namespaceLock.ReleaseMutex() }
    $namespaceLock.Dispose()
}
