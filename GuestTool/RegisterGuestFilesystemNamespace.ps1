#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('InstallProvider','PublishProfile','RecoverEmptyProfile','RetireProfile','UninstallProvider')][string]$Action,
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
        [int][Security.AccessControl.RegistryRights]::SetValue -bor [int][Security.AccessControl.RegistryRights]::CreateSubKey -bor
        [int][Security.AccessControl.RegistryRights]::Delete -bor
        [int][Security.AccessControl.RegistryRights]::ChangePermissions -bor [int][Security.AccessControl.RegistryRights]::TakeOwnership
    } else {
        [int][Security.AccessControl.FileSystemRights]::Write -bor [int][Security.AccessControl.FileSystemRights]::Delete -bor
        [int][Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles -bor
        [int][Security.AccessControl.FileSystemRights]::ChangePermissions -bor [int][Security.AccessControl.FileSystemRights]::TakeOwnership
    }
    foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
        if ($ace.AccessControlType -ne 'Allow' -or $ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) { continue }
        $sid = $ace.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value
        # CREATOR_OWNER is an inheritable template, not an untrusted account.
        # The actual owner was required to be trusted above; inherited concrete SIDs remain checked.
        if ($Registry -and $sid -eq 'S-1-3-0' -and ($ace.InheritanceFlags -band [Security.AccessControl.InheritanceFlags]::ContainerInherit)) { continue }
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
    [DllImport("ntdll.dll", ExactSpelling=true)]
    static extern int NtQueryKey(IntPtr key,int informationClass,[Out] byte[] information,uint length,out uint resultLength);
    [DllImport("advapi32.dll", ExactSpelling=true)]
    static extern int RegNotifyChangeKeyValue(IntPtr key,[MarshalAs(UnmanagedType.Bool)] bool subtree,uint filter,IntPtr signal,[MarshalAs(UnmanagedType.Bool)] bool asynchronous);
    public sealed class NameWatch : IDisposable {
        public Microsoft.Win32.RegistryKey Key { get; private set; }
        System.Threading.EventWaitHandle signal;
        internal NameWatch(Microsoft.Win32.RegistryKey key) {
            Key=key;
            try {
                signal=new System.Threading.EventWaitHandle(false,System.Threading.EventResetMode.ManualReset);
                // NAME plus THREAD_AGNOSTIC: keep one sticky registration alive
                // across PowerShell thread transitions, without resetting/rearming.
                int error=RegNotifyChangeKeyValue(Key.Handle.DangerousGetHandle(),false,0x10000001U,signal.SafeWaitHandle.DangerousGetHandle(),true);
                if(error!=0)throw new Win32Exception(error,"Cannot arm namespace parent-name watch");
            } catch { Dispose();throw; }
        }
        public void RequireUnchanged() {
            if(Key==null||signal==null||signal.WaitOne(0))
                throw new InvalidOperationException("A namespace parent changed during recovery; publication is refused.");
        }
        public void Dispose() {
            // Closing this independently opened key cancels its pending notify
            // before the corresponding event handle is released.
            if(Key!=null){Key.Dispose();Key=null;}
            if(signal!=null){signal.Dispose();signal=null;}
        }
    }
    public static NameWatch WatchParent(Microsoft.Win32.RegistryKey parent,string path) {
        return new NameWatch(OpenExact(parent,path,false));
    }
    public static Microsoft.Win32.RegistryKey OpenExact(Microsoft.Win32.RegistryKey parent,string path,bool writable) {
        return Open(parent,path,writable?0x2011fU:0x20119U);
    }
    public static Microsoft.Win32.RegistryKey OpenRecoveryLeaf(Microsoft.Win32.RegistryKey parent,string path) {
        // WRITE_DAC is requested only for the explicitly selected recovery leaf.
        return Open(parent,path,0x6011fU);
    }
    static Microsoft.Win32.RegistryKey Open(Microsoft.Win32.RegistryKey parent,string path,uint access) {
        IntPtr key;
        int error=RegOpenKeyExW(parent.Handle.DangerousGetHandle(),path,8,access,out key);
        if(error!=0)throw new Win32Exception(error,"Cannot open exact namespace recovery key");
        var handle=new Microsoft.Win32.SafeHandles.SafeRegistryHandle(key,true);
        try { return Microsoft.Win32.RegistryKey.FromHandle(handle,Microsoft.Win32.RegistryView.Registry64); }
        catch { handle.Dispose();throw; }
    }
    static byte[] QueryKey(Microsoft.Win32.RegistryKey key,int informationClass,int header,int nameLengthOffset) {
        // Both supported structures end in a counted UTF-16 name. Bound native
        // output and validate its structure before any managed string decoding.
        var buffer=new byte[65536];uint length;
        int status=NtQueryKey(key.Handle.DangerousGetHandle(),informationClass,buffer,(uint)buffer.Length,out length);
        if(status!=0)throw new InvalidOperationException("Namespace recovery key is not live or cannot be queried (NTSTATUS 0x"+unchecked((uint)status).ToString("X8")+").");
        if(length<(uint)header||length>(uint)buffer.Length)throw new InvalidOperationException("Invalid registry key information length.");
        uint nameLength=BitConverter.ToUInt32(buffer,nameLengthOffset);
        if((nameLength&1)!=0||nameLength>length-(uint)header)throw new InvalidOperationException("Invalid registry key Unicode name length.");
        return buffer;
    }
    public static string BasicName(Microsoft.Win32.RegistryKey key) {
        var basic=QueryKey(key,0,16,12);
        string result=System.Text.Encoding.Unicode.GetString(basic,16,checked((int)BitConverter.ToUInt32(basic,12)));
        if(result.Length==0||result.IndexOf('\0')>=0||result.IndexOf('\\')>=0)
            throw new InvalidOperationException("Invalid registry key basic name.");
        return result;
    }
    public static string LiveName(Microsoft.Win32.RegistryKey key) {
        // KeyNameInformation may cache an old full path across RegRenameKey.
        // Its prefix is diagnostic only; KeyBasicInformation supplies the current
        // basename. Parent watches and checks establish the traversal separately.
        string basic=BasicName(key);
        var name=QueryKey(key,3,4,0);
        string result=System.Text.Encoding.Unicode.GetString(name,4,checked((int)BitConverter.ToUInt32(name,0)));
        int separator=result.LastIndexOf('\\');
        if(separator<0||result.IndexOf('\0')>=0)throw new InvalidOperationException("Invalid registry key diagnostic path.");
        if(!String.Equals(basic,BasicName(key),StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Registry key basename changed during its query.");
        return result.Substring(0,separator+1)+basic;
    }
    public static void RequireLivePath(Microsoft.Win32.RegistryKey key,string expected) {
        int separator=expected.LastIndexOf('\\');
        if(separator<0||!String.Equals(BasicName(key),expected.Substring(separator+1),StringComparison.OrdinalIgnoreCase)||
            !String.Equals(LiveName(key),expected,StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Namespace recovery key basename or diagnostic path differs from its expected traversal.");
    }
    public static void RequireSame(Microsoft.Win32.RegistryKey first,Microsoft.Win32.RegistryKey second) {
        // A consistency check, not a standalone registry object identity proof.
        // Recovery also retains sticky parent-name notifications for the full walk.
        string expected=LiveName(first);
        RequireLivePath(second,expected);RequireLivePath(first,expected);
    }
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

function Assert-ProtectedRegistryHandle($Key,[switch]$Owned,[switch]$Empty,[switch]$AllowInheritedEmptyLeaf) {
    $acl = [Microsoft.Win32.RegistryAclExtensions]::GetAccessControl($Key)
    if (($AllowInheritedEmptyLeaf -and -not $Empty) -or
        (-not $acl.AreAccessRulesProtected -and -not ($AllowInheritedEmptyLeaf -and $Empty)) -or
        $acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'Recovery requires protected registry parents and trusted leaf ownership and DACLs.' }
    $raw = [Security.AccessControl.RawSecurityDescriptor]::new($acl.GetSecurityDescriptorBinaryForm(),0)
    if ($null -eq $raw.DiscretionaryAcl) { throw 'Recovery does not accept a null registry DACL.' }
    # WriteKey includes READ_CONTROL: use only actual mutation bits, so ReadKey remains readable.
    $mutation = [Security.AccessControl.RegistryRights]'SetValue,CreateSubKey,Delete,ChangePermissions,TakeOwnership'
    foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
        if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
            ($ace.RegistryRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'Recovery registry evidence permits untrusted modification.' }
    }
    if ($Key.GetValueNames() -contains 'SymbolicLinkValue') { throw 'Registry links are not recovery evidence.' }
    if ($Owned -and $Key.GetValue('NanaBoxOwner') -cne $owner) { throw 'Recovery requires existing product-owned namespace parents.' }
    if ($Empty -and ($Key.ValueCount -ne 0 -or $Key.SubKeyCount -ne 0)) { throw 'Recovery requires an existing exact empty namespace leaf.' }
}
function Assert-ProtectedExecutable([string]$Path,[string]$Name) {
    if ($Path -notmatch '^[A-Za-z]:\\' -or [IO.Path]::GetFileName($Path) -ine $Name -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw 'The hosted profile executable is invalid.' }
    $current = [IO.Path]::GetFullPath($Path)
    $depth = 0
    while ($current) {
        $item = Get-Item -LiteralPath $current -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Hosted executables cannot traverse reparse points.' }
        $acl = Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'The hosted executable path has an untrusted owner.' }
        $mutation = [Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation = $mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'The hosted executable path permits untrusted modification.' }
        }
        if (++$depth -gt 128) { throw 'The hosted executable path is too deep.' }
        $parent = [IO.Directory]::GetParent($current)
        if (-not $parent) { break }
        $current = $parent.FullName
    }
}
function Assert-HostedProfile([string]$ProfileText,[string]$ManagedText) {
    $base = 'HKLM:\SOFTWARE\WOW6432Node\WinFsp\Services\NanaBox.GuestFiles.'
    $bootstrapKey = $base + 'Bootstrap.' + $ProfileText
    $hostKey = $base + 'Host.' + $ProfileText
    Assert-TrustedAcl $bootstrapKey -Registry
    Assert-TrustedAcl $hostKey -Registry
    $bootstrap = Get-ItemProperty -LiteralPath $bootstrapKey
    $hosted = Get-ItemProperty -LiteralPath $hostKey
    if ($bootstrap.NanaBoxOwner -cne 'NanaBox.GuestFilesystem.v1' -or $bootstrap.RunAs -cne '.' -or
        $hosted.NanaBoxOwner -cne 'NanaBox.GuestFilesystem.v1' -or $hosted.RunAs -cne 'LocalSystem') { throw 'A complete owned ordinary-user Bootstrap and Host pair must exist first.' }
    $prefix = '--guest-bootstrap ' + $ProfileText + ' ' + $ManagedText + ' --runtime-root '
    $suffix = ' --runtime-service "' + $RuntimeService + '" --owner-sid ' + $UserSid + ' --mount %1 --instance %2'
    $command = [string]$bootstrap.CommandLine
    if (-not $command.StartsWith($prefix,[StringComparison]::Ordinal) -or -not $command.EndsWith($suffix,[StringComparison]::Ordinal) -or $command.Length -le $prefix.Length + $suffix.Length) { throw 'The hosted pair must target this exact managed identity, account and runtime service.' }
    $rootLiteral = $command.Substring($prefix.Length,$command.Length-$prefix.Length-$suffix.Length)
    if ($rootLiteral -notmatch '^"[A-Za-z]:\\(?:[^"%\r\n]|%%)+"$') { throw 'The hosted runtime root must be a fixed local directory literal.' }
    $runtimeRoot = $rootLiteral.Substring(1,$rootLiteral.Length-2).Replace('%%','%')
    $trailing = $runtimeRoot.Length - $runtimeRoot.TrimEnd([char]92).Length
    if ($trailing % 2 -ne 0) { throw 'The hosted runtime root has invalid command-line quoting.' }
    if ($trailing) { $runtimeRoot = $runtimeRoot.Substring(0,$runtimeRoot.Length-$trailing) + ('\' * ($trailing / 2)) }
    if ($runtimeRoot.Length -lt 4 -or $runtimeRoot.Substring(2).Contains(':') -or $runtimeRoot -match '(^|\\)\.\.?($|\\)' -or
        [IO.Path]::GetFullPath($runtimeRoot) -ine $runtimeRoot -or [IO.Path]::GetPathRoot($runtimeRoot) -ieq $runtimeRoot) { throw 'The hosted runtime root must be a normalized local directory.' }
    $fixed = $command.Substring('--guest-bootstrap '.Length,$command.Length-'--guest-bootstrap '.Length-' --mount %1 --instance %2'.Length)
    if ($hosted.CommandLine -cne ('--guest-broker-host ' + $fixed + ' --bootstrap %1 --mount %2 --instance %3')) { throw 'The hosted Bootstrap and Host runtime bindings differ.' }
    Assert-ProtectedExecutable $bootstrap.Executable 'nanabox-plan9-winfsp.exe'
    Assert-ProtectedExecutable $hosted.Executable 'NanaBox.exe'
}
function Write-ProfileValues($Key,[string]$ProfileText,[scriptblock]$RequireLive) {
    if ($RequireLive) { & $RequireLive }
    $Key.SetValue('NanaBoxOwner',$owner,[Microsoft.Win32.RegistryValueKind]::String)
    $Key.SetValue('RuntimeService',$RuntimeService,[Microsoft.Win32.RegistryValueKind]::String)
    $Key.SetValue('Instance',[guid]::NewGuid().ToString('D'),[Microsoft.Win32.RegistryValueKind]::String)
    # Profile is the last-write discovery commit marker, including recovery.
    if ($RequireLive) { & $RequireLive }
    $Key.SetValue('Profile',$ProfileText,[Microsoft.Win32.RegistryValueKind]::String)
    if ($RequireLive) { & $RequireLive }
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
if ($Action -eq 'RecoverEmptyProfile') {
    $namespaceStage = 'validate explicit empty profile recovery'
    Require-Identity
    $profileText = $ProfileId.ToString('D')
    $managedText = $ManagedId.ToString('D')
    $rootNative = '\REGISTRY\MACHINE\SOFTWARE\NanaBox\GuestFilesystemNamespace'
    $accountNative = $rootNative + '\' + $UserSid
    $leafNative = $accountNative + '\' + $managedText
    $root = $account = $leaf = $rootAgain = $accountAgain = $leafAgain = $null
    $softwareWatch = $productWatch = $rootWatch = $accountWatch = $null
    try {
        # Arm each parent's sticky NAME watch before opening the next child.
        # Unrelated child-name changes are also conservatively fatal to this run.
        $softwareWatch = [NanaBoxNamespaceRegistryCreation]::WatchParent([Microsoft.Win32.Registry]::LocalMachine,'SOFTWARE')
        [NanaBoxNamespaceRegistryCreation]::RequireLivePath($softwareWatch.Key,'\REGISTRY\MACHINE\SOFTWARE')
        Assert-TrustedAcl 'HKLM:\SOFTWARE' -Registry
        $productWatch = [NanaBoxNamespaceRegistryCreation]::WatchParent($softwareWatch.Key,'NanaBox')
        [NanaBoxNamespaceRegistryCreation]::RequireLivePath($productWatch.Key,'\REGISTRY\MACHINE\SOFTWARE\NanaBox')
        Assert-TrustedAcl 'HKLM:\SOFTWARE\NanaBox' -Registry
        $rootWatch = [NanaBoxNamespaceRegistryCreation]::WatchParent($productWatch.Key,'GuestFilesystemNamespace')
        $root = $rootWatch.Key
        [NanaBoxNamespaceRegistryCreation]::RequireLivePath($root,$rootNative)
        Assert-ProtectedRegistryHandle $root -Owned
        $accountWatch = [NanaBoxNamespaceRegistryCreation]::WatchParent($root,$UserSid)
        $account = $accountWatch.Key
        [NanaBoxNamespaceRegistryCreation]::RequireLivePath($account,$accountNative)
        Assert-ProtectedRegistryHandle $account -Owned
        $leaf = [NanaBoxNamespaceRegistryCreation]::OpenRecoveryLeaf($account,$managedText)
        [NanaBoxNamespaceRegistryCreation]::RequireLivePath($leaf,$leafNative)
        $requireLive = {
            foreach ($watch in @($softwareWatch,$productWatch,$rootWatch,$accountWatch)) { $watch.RequireUnchanged() }
            [NanaBoxNamespaceRegistryCreation]::RequireLivePath($softwareWatch.Key,'\REGISTRY\MACHINE\SOFTWARE')
            [NanaBoxNamespaceRegistryCreation]::RequireLivePath($productWatch.Key,'\REGISTRY\MACHINE\SOFTWARE\NanaBox')
            [NanaBoxNamespaceRegistryCreation]::RequireLivePath($root,$rootNative)
            [NanaBoxNamespaceRegistryCreation]::RequireLivePath($account,$accountNative)
            [NanaBoxNamespaceRegistryCreation]::RequireLivePath($leaf,$leafNative)
            $freshRoot = $freshAccount = $freshLeaf = $null
            try {
                $freshRoot = [NanaBoxNamespaceRegistryCreation]::OpenExact([Microsoft.Win32.Registry]::LocalMachine,'SOFTWARE\NanaBox\GuestFilesystemNamespace',$false)
                $freshAccount = [NanaBoxNamespaceRegistryCreation]::OpenExact($freshRoot,$UserSid,$false)
                $freshLeaf = [NanaBoxNamespaceRegistryCreation]::OpenExact($freshAccount,$managedText,$false)
                [NanaBoxNamespaceRegistryCreation]::RequireLivePath($freshRoot,$rootNative)
                [NanaBoxNamespaceRegistryCreation]::RequireLivePath($freshAccount,$accountNative)
                [NanaBoxNamespaceRegistryCreation]::RequireLivePath($freshLeaf,$leafNative)
                [NanaBoxNamespaceRegistryCreation]::RequireSame($root,$freshRoot)
                [NanaBoxNamespaceRegistryCreation]::RequireSame($account,$freshAccount)
                [NanaBoxNamespaceRegistryCreation]::RequireSame($leaf,$freshLeaf)
            } finally {
                foreach ($fresh in @($freshLeaf,$freshAccount,$freshRoot)) { if ($null -ne $fresh) { $fresh.Dispose() } }
            }
            foreach ($watch in @($softwareWatch,$productWatch,$rootWatch,$accountWatch)) { $watch.RequireUnchanged() }
        }.GetNewClosure()
        Assert-ProtectedRegistryHandle $leaf -Empty -AllowInheritedEmptyLeaf
        Assert-HostedProfile $profileText $managedText
        # Reopen the exact expected chain for a separate consistency check.
        # Neither KeyBody equality nor the cached full path is object identity;
        # sticky parent-name watches plus per-layer basic names guard the walk.
        # Deleted old handles fail the basic query.
        # The mutex and protected parents serialize supported provisioning, not
        # hostile administrators. An administrator can still disrupt this operation;
        # a failed postcheck reports failure and retains evidence, without rollback.
        $rootAgain = [NanaBoxNamespaceRegistryCreation]::OpenExact([Microsoft.Win32.Registry]::LocalMachine,'SOFTWARE\NanaBox\GuestFilesystemNamespace',$false)
        $accountAgain = [NanaBoxNamespaceRegistryCreation]::OpenExact($rootAgain,$UserSid,$false)
        $leafAgain = [NanaBoxNamespaceRegistryCreation]::OpenRecoveryLeaf($accountAgain,$managedText)
        [NanaBoxNamespaceRegistryCreation]::RequireSame($root,$rootAgain)
        [NanaBoxNamespaceRegistryCreation]::RequireSame($account,$accountAgain)
        [NanaBoxNamespaceRegistryCreation]::RequireSame($leaf,$leafAgain)
        Assert-ProtectedRegistryHandle $root -Owned
        Assert-ProtectedRegistryHandle $account -Owned
        Assert-ProtectedRegistryHandle $leaf -Empty -AllowInheritedEmptyLeaf
        & $requireLive
        $namespaceStage = 'protect exact empty recovery leaf'
        $leafAcl = [Microsoft.Win32.RegistryAclExtensions]::GetAccessControl($leaf)
        if (-not $leafAcl.AreAccessRulesProtected) {
            # Preserve the existing effective DACL by converting inherited ACEs
            # to explicit ACEs. No trustee, permission, or ownership is added.
            $leafAcl.SetAccessRuleProtection($true,$true)
            [Microsoft.Win32.RegistryAclExtensions]::SetAccessControl($leaf,$leafAcl)
        }
        Assert-ProtectedRegistryHandle $root -Owned
        Assert-ProtectedRegistryHandle $account -Owned
        Assert-ProtectedRegistryHandle $leaf -Empty
        & $requireLive
        $namespaceStage = 'publish recovered empty profile'
        Write-ProfileValues $leaf $profileText $requireLive
        Write-Output 'Existing empty namespace mapping recovered from its owned hosted profile pair.'
    } finally {
        foreach ($handle in @($leafAgain,$accountAgain,$rootAgain,$leaf)) { if ($null -ne $handle) { $handle.Dispose() } }
        foreach ($watch in @($accountWatch,$rootWatch,$productWatch,$softwareWatch)) { if ($null -ne $watch) { $watch.Dispose() } }
    }
    return
}
if ($Action -eq 'PublishProfile') {
    $namespaceStage = 'validate and publish protected profile'
    Require-Identity
    $profileText = $ProfileId.ToString('D')
    $managedText = $ManagedId.ToString('D')
    Assert-HostedProfile $profileText $managedText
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
    $publishedKey = [NanaBoxNamespaceRegistryCreation]::OpenExact([Microsoft.Win32.Registry]::LocalMachine,$key.Substring(6),$true)
    try { Write-ProfileValues $publishedKey $profileText } finally { $publishedKey.Dispose() }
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
    # A new content-addressed binary is a version update, not a different
    # provider identity. Existing processes may retain the old DLL while new
    # processes load the new registration; no loaded file is overwritten.
    if ($existingProvider.NanaBoxNetworkType -ne [uint32]$package.NetworkType) {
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
    if ($registered.NanaBoxNetworkType -ne [uint32]$package.NetworkType -or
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
