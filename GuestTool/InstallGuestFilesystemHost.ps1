#requires -Version 7.0
#requires -RunAsAdministrator
[CmdletBinding()]
param([string]$PackageDirectory = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess) { throw 'Use native 64-bit PowerShell on the host.' }
$PackageDirectory = (Resolve-Path -LiteralPath $PackageDirectory).Path
$manifestPath = Join-Path $PackageDirectory 'package.json'
$manifestBytes = [IO.File]::ReadAllBytes($manifestPath)
$manifestHash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($manifestBytes)).ToLowerInvariant()
$manifest = [Text.Encoding]::UTF8.GetString($manifestBytes).TrimStart([char]0xfeff) | ConvertFrom-Json
$architecture = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
if ($manifest.Version -ne 1 -or $manifest.Architecture.ToLowerInvariant() -cne $architecture -or @($manifest.Files).Count -gt 64) {
    throw 'The guest filesystem host package does not match this host architecture.'
}
$allowed = @('NanaBox.OciLayerImport.exe','HostedDeviceProbe.exe','HostedDeviceProbe.package.json','NanaBox.exe','NanaBox.DesktopHost.exe','NanaBox.GuestFilesystem.Session.exe','resources.pri','nanabox-plan9-winfsp.exe',
    'Mile.Xaml.Styles.SunValley.xbf','RegisterGuestFilesystemMount.ps1','RegisterGuestFilesystemNamespace.ps1','InstallGuestFilesystemHost.ps1',
    'NanaBox.GuestFilesystem.NetworkProvider.dll','GuestFilesystemNamespace.package.json',
    'GuestFilesystemNamespace.md','GuestFilesystemDesktop.md','GuestFilesystemHostMaintenance.md','GuestFilesystem.md','License.md','GuestFilesystemThirdPartyNotices.md')
$required = @('HostedDeviceProbe.exe','HostedDeviceProbe.package.json','NanaBox.exe','NanaBox.DesktopHost.exe','NanaBox.GuestFilesystem.Session.exe','nanabox-plan9-winfsp.exe','resources.pri','License.md')
$selected = @{}
foreach ($file in $manifest.Files) {
    $name = [string]$file.Name
    if ($name -notin $allowed -and $name -notmatch '^Mile\.[A-Za-z0-9.]+\.License\.md$') { throw 'The package contains an unexpected component name.' }
    if ($name -ne [IO.Path]::GetFileName($name) -or $name.Contains(':') -or $selected.ContainsKey($name) -or $file.SHA256 -notmatch '^[a-fA-F0-9]{64}$') {
        throw 'The package contains an invalid or duplicate component.'
    }
    $source = Join-Path $PackageDirectory $name
    $item = Get-Item -LiteralPath $source -Force
    if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        $item.Length -ne $file.Size -or (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ine $file.SHA256) {
        throw 'A package component failed its integrity check.'
    }
    $selected[$name] = $file
}
foreach ($name in $required) { if (-not $selected.ContainsKey($name)) { throw "A required host component is missing: $name" } }
$trusted = @('S-1-5-18','S-1-5-32-544','S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
function Assert-ProtectedPath([string]$Path) {
    $current=[IO.Path]::GetFullPath($Path); $depth=0
    while ($current) {
        $item=Get-Item -LiteralPath $current -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'The host installation cannot traverse links or junctions.' }
        $acl=Get-Acl -LiteralPath $current
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $trusted) { throw 'The host installation has an untrusted owner.' }
        $mutation=[Security.AccessControl.FileSystemRights]'WriteData,WriteExtendedAttributes,WriteAttributes,Delete,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership'
        if ($depth -le 1) { $mutation=$mutation -bor [Security.AccessControl.FileSystemRights]::AppendData }
        foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
            if ($ace.AccessControlType -eq 'Allow' -and -not ($ace.PropagationFlags -band [Security.AccessControl.PropagationFlags]::InheritOnly) -and
                ($ace.FileSystemRights -band $mutation) -and $ace.IdentityReference.Value -notin $trusted) { throw 'The host installation permits untrusted modification.' }
        }
        if (++$depth -gt 128) { throw 'The host installation path is too deep.' }
        $parent=[IO.Directory]::GetParent($current); if (-not $parent) { break }; $current=$parent.FullName
    }
}
$base = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\GuestFilesystemHost'
$version = 'Host-' + $manifestHash
$destination = Join-Path $base $version
$witness = Join-Path $destination 'package.json'
if (Test-Path -LiteralPath $destination) {
    Assert-ProtectedPath $destination
    if (-not (Test-Path -LiteralPath $witness -PathType Leaf)) { throw 'An existing host package has no manifest witness; it was retained.' }
    Assert-ProtectedPath $witness
    if ((Get-FileHash -LiteralPath $witness -Algorithm SHA256).Hash -ine $manifestHash) { throw 'The retained host package manifest does not match its identity.' }
}
foreach ($directory in @((Split-Path -Parent $base),$base,$destination)) {
    if (-not (Test-Path -LiteralPath $directory)) {
        $acl=[Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($directory),$acl)
    }
    Assert-ProtectedPath $directory
}
foreach ($name in $selected.Keys) {
    $target=Join-Path $destination $name; $file=$selected[$name]
    if (Test-Path -LiteralPath $target) {
        Assert-ProtectedPath $target
        if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $file.SHA256) { throw 'A different component occupies this protected package version.' }
        continue
    }
    $source=[IO.File]::OpenRead((Join-Path $PackageDirectory $name))
    try {
        $output=[IO.File]::Open($target,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $source.CopyTo($output) } finally { $output.Dispose() }
    } finally { $source.Dispose() }
    Assert-ProtectedPath $target
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $file.SHA256) { throw 'An installed component failed its integrity check.' }
}
# Publish the exact manifest only after every component passed verification.
# The full manifest hash covers frontend, resources and agent changes too.
if (-not (Test-Path -LiteralPath $witness)) {
    $output=[IO.File]::Open($witness,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try { $output.Write($manifestBytes,0,$manifestBytes.Length); $output.Flush($true) } finally { $output.Dispose() }
}
Assert-ProtectedPath $witness
if ((Get-FileHash -LiteralPath $witness -Algorithm SHA256).Hash -ine $manifestHash) { throw 'The protected host manifest failed verification.' }
# Install the exact build-owned readonly guest tool from the verified protected
# host package. The provider resolves this fixed path; no UI path/hash is accepted.
$toolSource = Join-Path $destination 'HostedDeviceProbe.exe'
$toolMetadata = Join-Path $destination 'HostedDeviceProbe.package.json'
$tool = Get-Content -LiteralPath $toolMetadata -Raw | ConvertFrom-Json
$toolKeys = @($tool.PSObject.Properties.Name | Sort-Object)
if (($toolKeys -join ',') -cne 'Architecture,Executable,PackageId,Sha256,Version' -or
    $tool.Version -ne 1 -or $tool.PackageId -cne 'NanaBox.HostedDeviceProbe.v1' -or
    $tool.Executable -cne 'HostedDeviceProbe.exe' -or
    $tool.Architecture -cne $(if ($architecture -eq 'arm64') { 'ARM64' } else { 'x64' }) -or
    $tool.Sha256 -cnotmatch '^[a-f0-9]{64}$' -or
    (Get-FileHash -LiteralPath $toolSource -Algorithm SHA256).Hash -ine $tool.Sha256) {
    throw 'The hosted device tool package contract or executable hash is invalid.'
}
$toolsRoot = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'NanaBox\Tools'
$probeRoot = Join-Path $toolsRoot 'HostedDeviceProbe'
$toolDirectory = Join-Path $probeRoot $tool.Architecture
foreach ($directory in @($toolsRoot,$probeRoot)) {
    if (-not (Test-Path -LiteralPath $directory)) {
        $acl=[Security.AccessControl.DirectorySecurity]::new()
        $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
        [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($directory),$acl)
    }
    Assert-ProtectedPath $directory
}
# The provider accepts read-only ancestors, but requires a private architecture
# leaf. Existing public/read-only leaves are retained and rejected, never migrated.
function Assert-PrivateToolPath([string]$Path, [switch]$DirectoryRoot) {
    Assert-ProtectedPath $Path
    $item = Get-Item -LiteralPath $Path -Force
    $acl = Get-Acl -LiteralPath $Path
    $privateOwners = @('S-1-5-18','S-1-5-32-544')
    if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $privateOwners -or
        ($DirectoryRoot -and (-not $item.PSIsContainer -or -not $acl.AreAccessRulesProtected))) {
        throw 'The hosted device tool must have a private SY/BA owner and protected architecture directory.'
    }
    foreach ($ace in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
        if ($ace.AccessControlType -eq 'Allow' -and $ace.IdentityReference.Value -notin $privateOwners) {
            throw 'The hosted device tool permits access outside SY/BA. Existing ACLs were retained.'
        }
    }
}
if (-not (Test-Path -LiteralPath $toolDirectory)) {
    $acl = [Security.AccessControl.DirectorySecurity]::new()
    $acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)')
    [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($toolDirectory),$acl)
}
Assert-PrivateToolPath $toolDirectory -DirectoryRoot
# Immutable v1: an upgrade requires a new package identity after share references
# and unknown effects have been reconciled. Never replace a retained executable.
foreach ($component in @(
    @{Source=$toolSource;Name='HostedDeviceProbe.exe';Hash=$tool.Sha256},
    @{Source=$toolMetadata;Name='package.json';Hash=(Get-FileHash -LiteralPath $toolMetadata -Algorithm SHA256).Hash}
)) {
    $target = Join-Path $toolDirectory $component.Name
    if (Test-Path -LiteralPath $target) {
        Assert-PrivateToolPath $target
        if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $component.Hash) {
            throw 'A different hosted device tool occupies the protected v1 package. It was retained.'
        }
        continue
    }
    $inputFile = [IO.File]::OpenRead($component.Source)
    try {
        $outputFile = [IO.File]::Open($target,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $inputFile.CopyTo($outputFile); $outputFile.Flush($true) } finally { $outputFile.Dispose() }
    } finally { $inputFile.Dispose() }
    # The new file inherits private SY/BA access. Normalize only its owner to BA
    # inside the already-private directory; existing files are never changed.
    $fileAcl = Get-Acl -LiteralPath $target
    $fileAcl.SetOwner([Security.Principal.SecurityIdentifier]::new('S-1-5-32-544'))
    Set-Acl -LiteralPath $target -AclObject $fileAcl
    Assert-PrivateToolPath $target
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $component.Hash) {
        throw 'The installed hosted device tool failed verification; it was retained for inspection.'
    }
}
$hostImage=Join-Path $destination 'NanaBox.exe'; Assert-ProtectedPath $hostImage
$start=[Diagnostics.ProcessStartInfo]::new(); $start.FileName=$hostImage; $start.UseShellExecute=$false; $start.CreateNoWindow=$true
$start.WorkingDirectory=$destination; $start.ArgumentList.Add('--guest-files-install-support')
$process=[Diagnostics.Process]::Start($start)
try {
    if (-not $process.WaitForExit(90000)) { throw 'Host component registration exceeded its budget. Inspect the exact child before retrying.' }
    if ($process.ExitCode -ne 0) { throw "Host component registration failed: $($process.ExitCode)" }
} finally { $process.Dispose() }
Write-Output 'Protected host components installed. Use NanaBox guest filesystem settings to approve accounts and manage desktop access.'
