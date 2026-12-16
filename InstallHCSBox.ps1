#requires -Version 5.1
#requires -RunAsAdministrator
[CmdletBinding()]
param([Parameter(Mandatory)][string]$PackageDirectory)
$ErrorActionPreference = 'Stop'

function Get-HcsNode([string]$Path, [bool]$Directory) {
    try { $a = [IO.File]::GetAttributes($Path) }
    catch [IO.FileNotFoundException] { return $false }
    catch [IO.DirectoryNotFoundException] { return $false }
    if (($a -band [IO.FileAttributes]::ReparsePoint) -or
        ([bool]($a -band [IO.FileAttributes]::Directory) -ne $Directory)) {
        throw "Refusing unexpected or linked installation path: $Path"
    }
    return $true
}

function Get-HcsBytes([string]$Path, [int]$Maximum) {
    if (-not (Get-HcsNode $Path $false)) { throw "Missing file: $Path" }
    $inputStream = [IO.File]::Open($Path, 'Open', 'Read', 'Read')
    try {
        if ($inputStream.Length -gt $Maximum) { throw "File exceeds its permitted length: $Path" }
        $bytes = [byte[]]::new([int]$inputStream.Length)
        $total = 0
        while ($total -lt $bytes.Length) {
            $got = $inputStream.Read($bytes, $total, $bytes.Length - $total)
            if ($got -eq 0) { throw "Incomplete file: $Path" }
            $total += $got
        }
        return ,$bytes
    } finally { $inputStream.Dispose() }
}

function Get-HcsSha([byte[]]$Bytes) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash($Bytes))).Replace('-', '').ToLowerInvariant() }
    finally { $sha.Dispose() }
}

function Set-HcsDurableBytes([string]$Path, [byte[]]$Bytes, [string]$Security='Protected') {
    $temporary = $Path + '.new-' + [Guid]::NewGuid().ToString('N')
    $backup = $temporary + '.old'
    $made = $false
    try {
        if ($Security -ne 'Shortcut' -and ('HcsBoxInstallerNative' -as [type])) {
            $h=[HcsBoxInstallerNative]::CreatePrivateFile($temporary,$Security -eq 'Private')
            $made=$true
            try { $out=[IO.FileStream]::new($h,[IO.FileAccess]::Write) } catch { $h.Dispose(); throw }
        } else {
            $out=[IO.File]::Open($temporary, 'CreateNew', 'Write', 'None')
            $made=$true
        }
        try { $out.Write($Bytes, 0, $Bytes.Length); $out.Flush($true) } finally { $out.Dispose() }
        $replace = Get-HcsNode $Path $false
        if ('HcsBoxInstallerNative' -as [type]) {
            [HcsBoxInstallerNative]::Publish($temporary, $Path, $replace)
        } elseif ($replace) {
            [IO.File]::Replace($temporary, $Path, $backup)
        } else {
            [IO.File]::Move($temporary, $Path)
        }
    } finally {
        if ($made) {
            [IO.File]::Delete($temporary)
            [IO.File]::Delete($backup)
        }
    }
}

function New-HcsDirectory([string]$Path) {
    if ('HcsBoxInstallerNative' -as [type]) { [HcsBoxInstallerNative]::CreateProtected($Path) }
    else {
        if (Get-HcsNode $Path $true) { throw "Directory already exists: $Path" }
        [IO.Directory]::CreateDirectory($Path) | Out-Null
    }
}

function Get-HcsPackage([string]$Source) {
    if (-not (Get-HcsNode $Source $true)) { throw 'Package directory is missing.' }
    $raw = Get-HcsBytes (Join-Path $Source 'package.json') 1048576
    $text = [Text.UTF8Encoding]::new($false, $true).GetString($raw).TrimStart([char]0xfeff)
    $manifest = ConvertFrom-Json -InputObject $text
    if ($manifest.Version -ne 1 -or $manifest.Architecture -ine 'x64' -or
        -not ($manifest.Files -is [array]) -or $manifest.Files.Count -lt 2 -or $manifest.Files.Count -gt 256) {
        throw 'Use the verified x64 HCSBox host package.'
    }
    $files = @{}
    $size = 0L
    foreach ($entry in $manifest.Files) {
        $name = [string]$entry.Name
        if ($name -cnotmatch '^[A-Za-z0-9][A-Za-z0-9_.-]{0,160}$' -or $name.EndsWith('.') -or
            $name -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)' -or
            $name -in @('package.json','Uninstall-HCSBox.ps1') -or $files.ContainsKey($name) -or
            ($entry.Size -isnot [int] -and $entry.Size -isnot [long]) -or $entry.Size -le 0 -or
            $entry.Size -gt 1073741824 -or $entry.SHA256 -notmatch '^[0-9a-f]{64}$') {
            throw "Invalid host package entry: $name"
        }
        $size += [long]$entry.Size
        if ($size -gt 2147483648) { throw 'Host package is too large.' }
        $files[$name] = $entry
    }
    if (-not $files.ContainsKey('NanaBox.exe') -or -not $files.ContainsKey('resources.pri')) {
        throw 'The host package is incomplete.'
    }
    return @{ Manifest=$raw; Files=$files }
}

function Assert-HcsPayload([string]$Path, $Entry) {
    if (-not (Get-HcsNode $Path $false) -or ([IO.FileInfo]::new($Path)).Length -ne $Entry.Size -or
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ine $Entry.SHA256) {
        throw "Package verification failed: $($Entry.Name)"
    }
}

function Assert-HcsRelease([string]$Release, $Package, [byte[]]$Uninstaller) {
    if (-not (Get-HcsNode $Release $true)) { throw 'Published release disappeared.' }
    if ('HcsBoxInstallerNative' -as [type]) { Assert-HcsProtectedDirectory $Release }
    $contents = @([IO.Directory]::EnumerateFileSystemEntries($Release))
    if ($contents.Count -ne $Package.Files.Count + 2) { throw 'The release has an unexpected file set.' }
    foreach ($name in @($Package.Files.Keys) + @('package.json','Uninstall-HCSBox.ps1')) {
        $file=Join-Path $Release $name
        if ('HcsBoxInstallerNative' -as [type]) { Assert-HcsProtectedPath $file $false }
        if ($Package.Files.ContainsKey($name)) { Assert-HcsPayload $file $Package.Files[$name] }
    }
    if ((Get-HcsSha (Get-HcsBytes (Join-Path $Release 'package.json') 1048576)) -cne (Get-HcsSha $Package.Manifest) -or
        (Get-HcsSha (Get-HcsBytes (Join-Path $Release 'Uninstall-HCSBox.ps1') 262144)) -cne (Get-HcsSha $Uninstaller)) {
        throw 'The installed release does not match the exact manifest and uninstaller.'
    }
}

function Publish-HcsRelease([string]$Source, [string]$Releases, [byte[]]$Uninstaller) {
    $package = Get-HcsPackage $Source
    $identity = (Get-HcsSha $package.Manifest) + ':' + (Get-HcsSha $Uninstaller)
    $release = Join-Path $Releases (Get-HcsSha ([Text.Encoding]::ASCII.GetBytes($identity)))
    if (Get-HcsNode $release $true) {
        Assert-HcsRelease $release $package $Uninstaller
        return $release
    }
    $stage = Join-Path $Releases ('.stage-' + [Guid]::NewGuid().ToString('N'))
    New-HcsDirectory $stage
    try {
        foreach ($name in ($package.Files.Keys | Sort-Object)) {
            $from = Join-Path $Source $name
            $to = Join-Path $stage $name
            if (-not (Get-HcsNode $from $false) -or ([IO.FileInfo]::new($from)).Length -ne $package.Files[$name].Size) {
                throw "Invalid or missing payload: $name"
            }
            $inputStream=[IO.File]::Open($from,'Open','Read','Read')
            try {
                if ($inputStream.Length -ne $package.Files[$name].Size) { throw "Payload changed while staging: $name" }
                if ('HcsBoxInstallerNative' -as [type]) {
                    $h=[HcsBoxInstallerNative]::CreatePrivateFile($to,$false)
                    try { $copied=[IO.FileStream]::new($h,[IO.FileAccess]::Write) } catch { $h.Dispose(); throw }
                } else { $copied=[IO.File]::Open($to,'CreateNew','Write','None') }
                try { $inputStream.CopyTo($copied); $copied.Flush($true) } finally { $copied.Dispose() }
            } finally { $inputStream.Dispose() }
            Assert-HcsPayload $to $package.Files[$name]
        }
        Set-HcsDurableBytes (Join-Path $stage 'package.json') $package.Manifest
        Set-HcsDurableBytes (Join-Path $stage 'Uninstall-HCSBox.ps1') $Uninstaller
        Assert-HcsRelease $stage $package $Uninstaller
        if ('HcsBoxInstallerNative' -as [type]) { [HcsBoxInstallerNative]::Publish($stage, $release, $false) }
        else { [IO.Directory]::Move($stage, $release) }
        Assert-HcsRelease $release $package $Uninstaller
        return $release
    } finally {
        # Only this invocation's private staging directory is removed. A
        # complete published version is retained even if activation fails.
        if (Get-HcsNode $stage $true) { [IO.Directory]::Delete($stage, $true) }
    }
}

function Save-HcsActivation([string]$Journal, $Receipt) {
    $json = ConvertTo-Json -InputObject $Receipt -Depth 8 -Compress
    Set-HcsDurableBytes $Journal ([Text.UTF8Encoding]::new($false).GetBytes($json)) 'Private'
}

function Read-HcsActivation([string]$Journal, [string]$Scope, [string[]]$Keys) {
    if (-not (Get-HcsNode $Journal $false)) { return $null }
    if ('HcsBoxInstallerNative' -as [type]) { Assert-HcsProtectedPath $Journal $false }
    $r = ConvertFrom-Json -InputObject ([Text.UTF8Encoding]::new($false,$true).GetString((Get-HcsBytes $Journal 2097152)))
    if (@($r.PSObject.Properties).Count -ne 5 -or $r.Version -ne 1 -or $r.Scope -cne $Scope -or
        ($r.Phase -cne 'Prepared' -and $r.Phase -cne 'Committed') -or
        $r.Slots.Count -ne $Keys.Count -or ($r.Attempted -isnot [int] -and $r.Attempted -isnot [long]) -or
        $r.Attempted -lt -1 -or $r.Attempted -ge $Keys.Count -or
        ($r.Phase -ceq 'Committed' -and $r.Attempted -ne $Keys.Count-1)) {
        throw 'An unrelated or invalid HCSBox activation journal is present. Retain it for reconciliation.'
    }
    for ($i=0; $i -lt $Keys.Count; $i++) {
        $slot = $r.Slots[$i]
        if ($slot.Key -cne $Keys[$i] -or @($slot.PSObject.Properties).Count -ne 3 -or
            ($null -ne $slot.Before -and $slot.Before -isnot [string]) -or
            ($null -ne $slot.Desired -and $slot.Desired -isnot [string])) {
            throw 'An invalid HCSBox activation member is present.'
        }
    }
    return $r
}

function Repair-HcsActivation([string]$Journal, [string]$Scope, [string[]]$Keys,
    [scriptblock]$Read, [scriptblock]$Write) {
    $previous = Read-HcsActivation $Journal $Scope $Keys
    if ($null -eq $previous) { return }
    if ($previous.Phase -ceq 'Committed') {
        foreach ($slot in $previous.Slots) {
            if ((& $Read $slot.Key) -cne $slot.Desired) { throw 'Committed activation readback diverged. Retain its journal.' }
        }
    } else {
        # Never overwrite an unrelated edit or infer an unapplied mutation.
        for ($i=$previous.Attempted; $i -ge 0; $i--) {
            $slot = $previous.Slots[$i]
            $current = & $Read $slot.Key
            if ($current -cne $slot.Before -and $current -cne $slot.Desired) {
                throw "Activation could not be reconciled: $($slot.Key). Its journal and both versions were retained."
            }
        }
        for ($i=$previous.Attempted; $i -ge 0; $i--) {
            $slot = $previous.Slots[$i]
            $current = & $Read $slot.Key
            if ($current -ceq $slot.Before) { continue }
            if ($current -cne $slot.Desired) { throw 'Activation changed during recovery. Its journal was retained.' }
            & $Write $slot.Key $slot.Before
            if ((& $Read $slot.Key) -cne $slot.Before) { throw 'Activation rollback could not be verified.' }
        }
    }
    [IO.File]::Delete($Journal)
}

function Set-HcsActivation([string]$Journal, [string]$Scope, [Collections.IDictionary]$Desired,
    [scriptblock]$Read, [scriptblock]$Write) {
    $keys = [string[]]@($Desired.Keys)
    Repair-HcsActivation $Journal $Scope $keys $Read $Write
    $slots = @(
        foreach ($key in $keys) {
            # Only a new activation may adopt metadata. Recovery uses exact
            # before/desired bytes even if an older version adopted a custom link.
            [pscustomobject]@{ Key=$key; Before=(& $Read $key $true); Desired=$Desired[$key] }
        }
    )
    $receipt = [pscustomobject]@{ Version=1; Scope=$Scope; Phase='Prepared'; Attempted=-1; Slots=$slots }
    Save-HcsActivation $Journal $receipt
    try {
        for ($i=0; $i -lt $slots.Count; $i++) {
            $slot = $slots[$i]
            if ((& $Read $slot.Key) -cne $slot.Before) { throw 'Desktop activation changed before cutover.' }
            $receipt.Attempted = $i
            Save-HcsActivation $Journal $receipt
            if ($slot.Before -cne $slot.Desired) { & $Write $slot.Key $slot.Desired }
            if ((& $Read $slot.Key) -cne $slot.Desired) { throw "Failed to verify activation: $($slot.Key)" }
        }
        $receipt.Phase = 'Committed'
        Save-HcsActivation $Journal $receipt
    } catch {
        $failure = $_
        try {
            $resolved=Read-HcsActivation $Journal $Scope $keys
            Repair-HcsActivation $Journal $Scope $keys $Read $Write
            if ($null -ne $resolved -and $resolved.Phase -ceq 'Committed') { return }
        }
        catch { throw "Activation failed and automatic rollback could not be verified. Keep the journal and retained release directories. $($_.Exception.Message)" }
        throw $failure
    }
    Repair-HcsActivation $Journal $Scope $keys $Read $Write
}

function Get-HcsVersionUninstaller {
@'
#requires -Version 5.1
#requires -RunAsAdministrator
$ErrorActionPreference='Stop'
$root=Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'HCSBox'
$releases=Join-Path $root 'Releases'
$release=[IO.Path]::GetFullPath($PSScriptRoot)
if ([IO.Path]::GetDirectoryName($release) -ine $releases -or [IO.Path]::GetFileName($release) -cnotmatch '^[0-9a-f]{64}$') {
    throw 'Unexpected HCSBox release path.'
}
foreach($path in @($root,$releases,$release)) {
    if (([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::ReparsePoint)) { throw 'Refusing a linked HCSBox directory.' }
}
$pending=Join-Path $root 'hcsbox-activation.json'
$gate=[IO.File]::Open((Join-Path $root 'hcsbox-install.lock'),'Open','ReadWrite','None')
try {
    if ([IO.File]::Exists($pending)) { throw 'Rerun the installer to reconcile its incomplete activation first.' }
    $subkey='Software\Microsoft\Windows\CurrentVersion\Uninstall\HCSBox'
    $registry=[Microsoft.Win32.Registry]::LocalMachine
    $key=$registry.OpenSubKey($subkey,$true)
    if ($null -eq $key) { throw 'This release is not the active HCSBox installation.' }
    try {
        if ($key.GetValue('InstallLocation','') -ine $release -or $key.GetValue('DisplayName','') -cne 'HCSBox') {
            throw 'This release is not the active HCSBox installation.'
        }
        $prefix=$release+'\'
        if (Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) }) {
            throw 'Close applications using this release before uninstalling.'
        }
        if (Get-CimInstance Win32_Service | Where-Object { $_.PathName -and $_.PathName.IndexOf($prefix,[StringComparison]::OrdinalIgnoreCase) -ge 0 }) {
            throw 'An installed service still references this release. Migrate or remove that registration explicitly first.'
        }
        $allowed=@{'package.json'=$true;'Uninstall-HCSBox.ps1'=$true}
        $manifest=Get-Content -LiteralPath (Join-Path $release 'package.json') -Raw | ConvertFrom-Json
        foreach($entry in $manifest.Files) { $allowed[[string]$entry.Name]=$true }
        foreach($path in [IO.Directory]::EnumerateFileSystemEntries($release)) {
            if (-not $allowed.ContainsKey([IO.Path]::GetFileName($path)) -or
                ([IO.File]::GetAttributes($path) -band ([IO.FileAttributes]::ReparsePoint -bor [IO.FileAttributes]::Directory))) {
                throw 'This release contains unrelated or linked data. Nothing was removed.'
            }
        }
        Add-Type -AssemblyName Microsoft.VisualBasic
        $shell=New-Object -ComObject WScript.Shell
        $target=Join-Path $release 'NanaBox.exe'
        # Other versions, unrelated shortcuts, VM data and every registration
        # for a runtime service are outside this uninstall.
        foreach($folder in @([Environment]::GetFolderPath('Desktop'),[Environment]::GetFolderPath('CommonPrograms'))) {
            foreach($name in @('HCSBox.lnk','HCSBox - Authorized Guests.lnk')) {
                $link=Join-Path $folder $name
                if ([IO.File]::Exists($link) -and
                    -not ([IO.File]::GetAttributes($link) -band [IO.FileAttributes]::ReparsePoint) -and
                    $shell.CreateShortcut($link).TargetPath -ieq $target) {
                    [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile($link,'OnlyErrorDialogs','SendToRecycleBin')
                }
            }
        }
        [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory($release,'OnlyErrorDialogs','SendToRecycleBin')
        foreach($name in @('DisplayName','DisplayVersion','Publisher','InstallLocation','DisplayIcon','UninstallString','URLInfoAbout','InstallDate','NoModify','NoRepair')) {
            $key.DeleteValue($name,$false)
        }
        $key.Flush()
        $empty=$key.ValueCount -eq 0 -and $key.SubKeyCount -eq 0
    } finally { $key.Dispose() }
    if ($empty) { $registry.DeleteSubKey($subkey,$false) }
} finally { $gate.Dispose() }
'@
}

function Assert-HcsProtectedDirectory([string]$Path) { Assert-HcsProtectedPath $Path $true }

function Assert-HcsProtectedPath([string]$Path,[bool]$Directory) {
    if (-not (Get-HcsNode $Path $Directory)) { throw "Missing protected installation path: $Path" }
    $acl = Get-Acl -LiteralPath $Path
    $sidType = [Security.Principal.SecurityIdentifier]
    $trusted = @('S-1-5-18','S-1-5-32-544')
    if ($acl.GetOwner($sidType).Value -notin $trusted) { throw "Installation directory has an unexpected owner: $Path" }
    # FILE_ADD_FILE, FILE_ADD_SUBDIRECTORY, DELETE_CHILD, DELETE, WRITE_DAC,
    # WRITE_OWNER, WRITE_ATTRIBUTES and WRITE_EA. Read/execute grants are fine.
    $write = 0x500D0156L
    foreach ($rule in $acl.GetAccessRules($true,$true,$sidType)) {
        if ($rule.AccessControlType -ne 'Allow') { continue }
        if (([long]$rule.FileSystemRights -band $write) -and $rule.IdentityReference.Value -notin $trusted) {
            throw "Installation directory has an unexpected writer: $Path"
        }
    }
}

function Enter-HcsPath([string]$Path, [Collections.Generic.List[IDisposable]]$Pins) {
    if ([IO.Path]::GetPathRoot($Path) -notmatch '^[A-Za-z]:\\$') { throw "Use an ordinary local installation directory: $Path" }
    $chain=[Collections.Generic.List[string]]::new()
    $current = [IO.Path]::GetFullPath($Path)
    while ($current) {
        $chain.Add($current)
        $parent = [IO.Directory]::GetParent($current)
        $current = if ($parent) { $parent.FullName } else { $null }
    }
    for ($i=$chain.Count-1;$i -ge 0;$i--) { $Pins.Add([HcsBoxInstallerNative]::PinDirectory($chain[$i])) }
}

function Test-HcsOwnedLocation([string]$Location,[string]$Root) {
    if ($Location -ieq $Root) { return $true }
    if (-not $Location) { return $false }
    $prefix = (Join-Path $Root 'Releases') + [IO.Path]::DirectorySeparatorChar
    return $Location.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase) -and
        $Location.Substring($prefix.Length) -cmatch '^[0-9a-f]{64}$'
}

function Get-HcsShortcutArguments([string]$Key) {
    switch -CaseSensitive ($Key) {
        'L:Desktop' { return '' }
        'L:Programs' { return '' }
        'L:Authorized' { return '--authorized-guests' }
        default { throw 'Unknown HCSBox shortcut slot.' }
    }
}

function Test-HcsShortcutOwnership($Shortcut,[string]$Root,[string]$Key) {
    $target = [string]$Shortcut.TargetPath
    if (-not $target -or [IO.Path]::GetFileName($target) -ine 'NanaBox.exe') { return $false }
    $location = [IO.Path]::GetDirectoryName($target)
    return (Test-HcsOwnedLocation $location $Root) -and
        ([string]$Shortcut.Arguments -ceq (Get-HcsShortcutArguments $Key)) -and
        ([string]$Shortcut.WorkingDirectory -ieq $location)
}

function Get-HcsShortcutState([string]$Path,[string]$Root,[string]$Key,$Shell,[bool]$Adopt) {
    if (-not (Get-HcsNode $Path $false)) { return $null }
    if (-not $Adopt) {
        # A protected receipt, not today's ownership rules, authorizes rolling
        # back exactly the old state. A differing byte snapshot never qualifies.
        return 'B:'+[Convert]::ToBase64String((Get-HcsBytes $Path 131072))
    }
    # Hold read sharing through both the shortcut inspection and the snapshot.
    # The path must refer to the same ordinary file for both operations.
    $pin = [IO.File]::Open($Path,'Open','Read','Read')
    try {
        if ($pin.Length -gt 131072) { throw "Shortcut exceeds its permitted length: $Path" }
        if (-not (Test-HcsShortcutOwnership ($Shell.CreateShortcut($Path)) $Root $Key)) {
            throw "A customized or unrelated shortcut named HCSBox was left alone: $Path"
        }
        return 'B:'+[Convert]::ToBase64String((Get-HcsBytes $Path 131072))
    } finally { $pin.Dispose() }
}

function New-HcsShortcutBytes([string]$Root,[string]$Release,[string]$Key,$Shell) {
    $tmp = Join-Path $Root ('.render-' + [Guid]::NewGuid().ToString('N') + '.lnk')
    try {
        $exe = Join-Path $Release 'NanaBox.exe'
        $link = $Shell.CreateShortcut($tmp)
        $link.TargetPath=$exe; $link.WorkingDirectory=$Release; $link.IconLocation=$exe+',0'
        $arguments = [string](Get-HcsShortcutArguments $Key)
        $link.Arguments=$arguments
        $link.Description=if ($Key -ceq 'L:Authorized') { 'View approved running HCSBox guests without elevation' } else { 'HCSBox virtual machine manager' }
        $link.Save()
        $reopened = $Shell.CreateShortcut($tmp)
        if ($reopened.TargetPath -ine $exe -or $reopened.WorkingDirectory -ine $Release -or
            [string]$reopened.Arguments -cne $arguments) {
            throw 'The generated shortcut did not verify.'
        }
        return [Convert]::ToBase64String((Get-HcsBytes $tmp 131072))
    } finally { [IO.File]::Delete($tmp) }
}

if (-not ('HcsBoxInstallerNative' -as [type])) { Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class HcsBoxInstallerNative
{
    [StructLayout(LayoutKind.Sequential)]
    private struct SecurityAttributes { public int Size; public IntPtr Descriptor; public int Inherit; }
    [StructLayout(LayoutKind.Sequential, Size=52)]
    private struct HandleInformation { public uint Attributes; }

    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    private static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr security, uint creation, uint flags, IntPtr template);
    [DllImport("kernel32.dll", EntryPoint="CreateFileW", CharSet=CharSet.Unicode, SetLastError=true)]
    private static extern SafeFileHandle CreateWithSecurity(string name,uint access,uint share,ref SecurityAttributes security,uint creation,uint flags,IntPtr template);
    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern bool GetFileInformationByHandle(SafeFileHandle file, out HandleInformation information);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    private static extern bool CreateDirectory(string path, ref SecurityAttributes security);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    private static extern bool MoveFileEx(string source, string destination, uint flags);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    private static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(string input, uint revision, out IntPtr descriptor, IntPtr size);
    [DllImport("kernel32.dll")]
    private static extern IntPtr LocalFree(IntPtr pointer);
    private static Exception Win32() { return new Win32Exception(Marshal.GetLastWin32Error()); }

    public static SafeFileHandle PinDirectory(string path)
    {
        var file = CreateFile(path,0x80,3,IntPtr.Zero,3,0x02200000,IntPtr.Zero);
        if (file.IsInvalid) { var error=Win32(); file.Dispose(); throw error; }
        HandleInformation information;
        if (!GetFileInformationByHandle(file,out information)) { var error=Win32(); file.Dispose(); throw error; }
        if ((information.Attributes & 0x410) != 0x10) { file.Dispose(); throw new InvalidOperationException("Installation paths cannot traverse links."); }
        return file;
    }
    public static void CreateProtected(string path)
    {
        IntPtr descriptor;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptor("O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)",1,out descriptor,IntPtr.Zero)) throw Win32();
        try {
            var security=new SecurityAttributes { Size=Marshal.SizeOf(typeof(SecurityAttributes)),Descriptor=descriptor };
            if (!CreateDirectory(path,ref security)) throw Win32();
        } finally { LocalFree(descriptor); }
    }
    public static SafeFileHandle CreatePrivateFile(string path,bool noUsers)
    {
        IntPtr descriptor;
        var sddl="O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)"+(noUsers?"":"(A;;FRFX;;;BU)");
        if (!ConvertStringSecurityDescriptorToSecurityDescriptor(sddl,1,out descriptor,IntPtr.Zero)) throw Win32();
        try {
            var security=new SecurityAttributes { Size=Marshal.SizeOf(typeof(SecurityAttributes)),Descriptor=descriptor };
            var file=CreateWithSecurity(path,0x40000000,0,ref security,1,0x80,IntPtr.Zero);
            if (file.IsInvalid) { var error=Win32(); file.Dispose(); throw error; }
            return file;
        } finally { LocalFree(descriptor); }
    }
    public static void Publish(string source,string destination,bool replace)
    {
        if (!MoveFileEx(source,destination,8u|(replace?1u:0u))) throw Win32();
    }
}
'@
}

if (-not [Environment]::Is64BitProcess) { throw 'Run the x64 package from native 64-bit PowerShell.' }
$PackageDirectory = (Resolve-Path -LiteralPath $PackageDirectory).Path
$root = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'HCSBox'
$releases = Join-Path $root 'Releases'
$layout = Join-Path $root 'hcsbox-managed-layout'
$journal = Join-Path $root 'hcsbox-activation.json'
$pins = [Collections.Generic.List[IDisposable]]::new()
$gate = $null
try {
    Enter-HcsPath ([IO.Path]::GetDirectoryName($root)) $pins
    if (-not (Get-HcsNode $root $true)) { New-HcsDirectory $root }
    Enter-HcsPath $root $pins
    Assert-HcsProtectedDirectory $root
    $lockPath = Join-Path $root 'hcsbox-install.lock'
    $verifyBootstrap = {
        if (Get-HcsNode $layout $false) { return }
        $unexpected = @([IO.Directory]::EnumerateFileSystemEntries($root) | Where-Object { $_ -ine $lockPath })
        if ($unexpected.Count -ne 0) {
            if ((Get-HcsNode $releases $true) -or -not (Get-HcsNode (Join-Path $root 'NanaBox.exe') $false)) {
                throw 'The existing HCSBox directory is not a recognized installation. Its contents were left unchanged.'
            }
            $legacy = Get-HcsPackage $root
            foreach ($name in @('NanaBox.exe','resources.pri')) {
                Assert-HcsPayload (Join-Path $root $name) $legacy.Files[$name]
            }
        }
    }
    & $verifyBootstrap
    [void](Get-HcsNode $lockPath $false)
    $gate = [IO.File]::Open($lockPath,'OpenOrCreate','ReadWrite','None')
    & $verifyBootstrap
    if (-not (Get-HcsNode $layout $false)) {
        Set-HcsDurableBytes $layout ([Text.Encoding]::ASCII.GetBytes("HCSBox immutable host release layout v1"))
    }
    Assert-HcsProtectedPath $layout $false
    if ([Text.Encoding]::ASCII.GetString((Get-HcsBytes $layout 128)) -cne 'HCSBox immutable host release layout v1') {
        throw 'Unknown HCSBox installation layout.'
    }
    if (-not (Get-HcsNode $releases $true)) { New-HcsDirectory $releases }
    Enter-HcsPath $releases $pins
    Assert-HcsProtectedDirectory $releases

    $desktop=[Environment]::GetFolderPath('Desktop')
    $programs=[Environment]::GetFolderPath('CommonPrograms')
    foreach ($folder in @($desktop,$programs)) { Enter-HcsPath $folder $pins }
    $shortcutPaths=[ordered]@{
        'L:Desktop'=(Join-Path $desktop 'HCSBox.lnk')
        'L:Programs'=(Join-Path $programs 'HCSBox.lnk')
        'L:Authorized'=(Join-Path $programs 'HCSBox - Authorized Guests.lnk')
    }
    $fields=@('DisplayName','DisplayVersion','Publisher','InstallLocation','DisplayIcon','UninstallString','URLInfoAbout','InstallDate','NoModify','NoRepair')
    $subkey='Software\Microsoft\Windows\CurrentVersion\Uninstall\HCSBox'
    $registry=[Microsoft.Win32.Registry]::LocalMachine
    $shell=New-Object -ComObject WScript.Shell
    $scope=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value + '|' + (@($shortcutPaths.Values) -join '|')
    $read = {
        param([string]$Key,[bool]$Adopt=$false)
        if ($shortcutPaths.Contains($Key)) {
            return (Get-HcsShortcutState $shortcutPaths[$Key] $root $Key $shell $Adopt)
        }
        $name=$Key.Substring(2)
        $keyHandle=$registry.OpenSubKey($subkey)
        if ($null -eq $keyHandle) { return $null }
        try {
            if ($Key -ceq 'R:Key') { return 'K:Present' }
            $v=$keyHandle.GetValue($name,$null,[Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
            if ($null -eq $v) { return $null }
            $kind=$keyHandle.GetValueKind($name)
            if ($kind -eq 'DWord' -and $name -in @('NoModify','NoRepair')) { return 'D:'+([string]$v) }
            if ($kind -eq 'String' -and $name -notin @('NoModify','NoRepair') -and ([string]$v).Length -le 4096) { return 'S:'+([string]$v) }
            throw "Unexpected existing HCSBox registration value: $name"
        } finally { $keyHandle.Dispose() }
    }
    $write = {
        param([string]$Key,[object]$State)
        if ($shortcutPaths.Contains($Key)) {
            $path=$shortcutPaths[$Key]
            if ($null -eq $State) { if (Get-HcsNode $path $false) { [IO.File]::Delete($path) }; return }
            if (-not $State.StartsWith('B:')) { throw 'Invalid shortcut state.' }
            Set-HcsDurableBytes $path ([Convert]::FromBase64String($State.Substring(2))) 'Shortcut'
            return
        }
        if ($Key -ceq 'R:Key') {
            if ($null -eq $State) {
                $existing=$registry.OpenSubKey($subkey)
                if ($null -eq $existing) { return }
                try {
                    if ($existing.ValueCount -ne 0 -or $existing.SubKeyCount -ne 0) {
                        throw 'An unexpected registry value prevents removing the provisional HCSBox key.'
                    }
                } finally { $existing.Dispose() }
                $registry.DeleteSubKey($subkey,$false)
            } elseif ($State -ceq 'K:Present') {
                $provisional=$registry.CreateSubKey($subkey)
                try { $provisional.Flush() } finally { $provisional.Dispose() }
            } else { throw 'Invalid uninstall registration key state.' }
            return
        }
        $name=$Key.Substring(2)
        if ($name -notin $fields) { throw 'Unknown uninstall registration value.' }
        $keyHandle=if ($null -eq $State) { $registry.OpenSubKey($subkey,$true) } else { $registry.CreateSubKey($subkey) }
        if ($null -eq $keyHandle) { return }
        try {
            if ($null -eq $State) { $keyHandle.DeleteValue($name,$false) }
            elseif ($State.StartsWith('D:') -and $name -in @('NoModify','NoRepair')) {
                $keyHandle.SetValue($name,[int]::Parse($State.Substring(2)),[Microsoft.Win32.RegistryValueKind]::DWord)
            } elseif ($State.StartsWith('S:') -and $name -notin @('NoModify','NoRepair')) {
                $keyHandle.SetValue($name,$State.Substring(2),[Microsoft.Win32.RegistryValueKind]::String)
            } else { throw 'Invalid uninstall registration state.' }
            $keyHandle.Flush()
        } finally { $keyHandle.Dispose() }
    }
    $keys=[string[]](@($shortcutPaths.Keys) + @('R:Key') + @($fields | ForEach-Object { 'R:'+$_ }))
    Repair-HcsActivation $journal $scope $keys $read $write
    $prior=$registry.OpenSubKey($subkey)
    if ($null -ne $prior) {
        try {
            if ($prior.ValueCount -gt 0 -and ($null -eq $prior.GetValue('DisplayName') -or $null -eq $prior.GetValue('InstallLocation'))) {
                throw 'An incomplete uninstall registration was left alone.'
            }
        } finally { $prior.Dispose() }
    }
    $priorLocation=& $read 'R:InstallLocation'
    $priorDisplay=& $read 'R:DisplayName'
    if (($null -ne $priorDisplay -and $priorDisplay -cne 'S:HCSBox') -or
        ($null -ne $priorLocation -and -not (Test-HcsOwnedLocation ($priorLocation.Substring(2)) $root))) {
        throw 'An unrelated uninstall registration prevents activating HCSBox.'
    }
    $uninstallBytes=[Text.UTF8Encoding]::new($false).GetBytes((Get-HcsVersionUninstaller))
    $release=Publish-HcsRelease $PackageDirectory $releases $uninstallBytes
    $exe=Join-Path $release 'NanaBox.exe'
    $version=([Diagnostics.FileVersionInfo]::GetVersionInfo($exe)).ProductVersion
    if (-not $version) { $version='2.0.1701.0' }
    $uninstallPath=Join-Path $release 'Uninstall-HCSBox.ps1'
    $powerShell=Join-Path ([Environment]::GetFolderPath('Windows')) 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $desired=[ordered]@{}
    $normal='B:'+(New-HcsShortcutBytes $root $release 'L:Desktop' $shell)
    $desired['L:Desktop']=$normal
    $desired['L:Programs']=$normal
    $desired['L:Authorized']='B:'+(New-HcsShortcutBytes $root $release 'L:Authorized' $shell)
    $desired['R:Key']='K:Present'
    $desired['R:DisplayName']='S:HCSBox'
    $desired['R:DisplayVersion']='S:'+$version
    $desired['R:Publisher']='S:HCSBox contributors'
    $desired['R:InstallLocation']='S:'+$release
    $desired['R:DisplayIcon']='S:'+$exe+',0'
    $desired['R:UninstallString']='S:"'+$powerShell+'" -NoProfile -ExecutionPolicy Bypass -File "'+$uninstallPath+'"'
    $desired['R:URLInfoAbout']='S:https://github.com/HSOS6Miyabi/HCSBox'
    $desired['R:InstallDate']='S:'+(Get-Date -Format yyyyMMdd)
    $desired['R:NoModify']='D:1'
    $desired['R:NoRepair']='D:1'
    Set-HcsActivation $journal $scope $desired $read $write
    Write-Output $release
} finally {
    if ($gate) { $gate.Dispose() }
    foreach ($pin in $pins) { $pin.Dispose() }
}
