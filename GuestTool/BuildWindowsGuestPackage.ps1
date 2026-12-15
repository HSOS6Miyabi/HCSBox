#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$GuestToolDirectory = $PSScriptRoot,
    [Parameter(Mandatory)][string]$OutputZip
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($GuestToolDirectory)
$target = [IO.Path]::GetFullPath($OutputZip)

# Older guest services enforce this exact seven-file contract. Never add
# launchers, drivers or sidecars to the VSOCK maintenance archive.
$maintenance = [IO.Path]::GetFileName($target) -ceq 'WindowsGuestTool-x64.zip'
if (!$maintenance -and [IO.Path]::GetFileName($target) -cne 'WindowsGuestSetup-x64.zip') {
    throw 'Choose WindowsGuestTool-x64.zip for maintenance or WindowsGuestSetup-x64.zip for installation media.'
}
$payload = @(
    'InstallWindowsGuest.ps1','UninstallWindowsGuest.ps1','nanabox-guest-tool.exe',
    'nanabox-gpu.exe','InstallWindowsGpuTool.ps1','UninstallWindowsGpuTool.ps1','README.md'
)
# Keep the initial setup bundle separate from optional filesystem, GPU
# transport and VSS assets in the full build artifact. Both host downloads
# are limited to 32 MiB. The first member is stored for the DVD reader.
$files = if ($maintenance) { $payload } else {
    @('HCSBoxGuestToolSetup.exe') + $payload + @('arm64/HCSBoxGuestToolSetup.exe','arm64/nanabox-guest-tool.exe')
}
$manifest = [Collections.Generic.List[object]]::new()
$unpacked = 0L
$expected = [Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
foreach ($name in $files) {
    $source = Get-Item -LiteralPath (Join-Path $root $name) -Force
    if ($source.PSIsContainer -or $source.Length -eq 0 -or ($source.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Missing or irregular Windows Guest Tool package input: $name"
    }
    if ([string]::Equals($source.FullName,$target,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'The output ZIP cannot overwrite an input file.'
    }
    $hash = (Get-FileHash -LiteralPath $source.FullName -Algorithm SHA256).Hash
    $expected.Add($name,$hash)
    $unpacked += $source.Length
    $manifest.Add([ordered]@{Name=$name; Size=$source.Length; SHA256=$hash.ToLowerInvariant()})
}
if ($maintenance) {
    $json = [ordered]@{
        Version=1; Package='WindowsGuestTool-x64'; Architecture='x64'; Files=$manifest
    } | ConvertTo-Json -Depth 5
    $metadata = [Text.Encoding]::UTF8.GetBytes($json)
    if ($metadata.Length -gt 64KB -or ($unpacked + $metadata.Length) -gt 64MB) {
        throw 'Maintenance payload exceeds the guest unpacking limits.'
    }
    $body = [IO.MemoryStream]::new($metadata)
    try { $expected.Add('package.json',(Get-FileHash -InputStream $body -Algorithm SHA256).Hash) }
    finally { $body.Dispose() }
}

[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
$temp = $target + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
try {
    $stream = [IO.File]::Open($temp,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try {
        $zip = [IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create,$true)
        try {
            foreach ($name in $files) {
                $level = if ($name -ceq 'HCSBoxGuestToolSetup.exe') { 'NoCompression' } else { 'Optimal' }
                [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,(Join-Path $root $name),$name,$level) | Out-Null
            }
            if ($maintenance) {
                $content = $zip.CreateEntry('package.json').Open()
                try { $content.Write($metadata,0,$metadata.Length) }
                finally { $content.Dispose() }
            }
        } finally { $zip.Dispose() }
    } finally { $stream.Dispose() }

    if ((Get-Item -LiteralPath $temp).Length -gt 32MB) {
        throw 'The guest package exceeds the host fetch limit of 32 MiB.'
    }

    if (!$maintenance) {
        # Check the actual local ZIP header, not just compressed length. Equal
        # lengths alone cannot distinguish method 0 from an equal-size deflate.
        $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($temp))
        try {
            $header = $reader.ReadBytes(30)
            if ($header.Length -ne 30 -or [BitConverter]::ToUInt32($header,0) -ne 0x04034b50 -or
                ([BitConverter]::ToUInt16($header,6) -band 0xF7FF) -ne 0 -or
                [BitConverter]::ToUInt16($header,8) -ne 0 -or
                [BitConverter]::ToUInt32($header,18) -eq 0 -or
                [BitConverter]::ToUInt32($header,18) -ne [BitConverter]::ToUInt32($header,22) -or
                [Text.Encoding]::ASCII.GetString($reader.ReadBytes([BitConverter]::ToUInt16($header,26))) -cne 'HCSBoxGuestToolSetup.exe') {
                throw 'The first ZIP member must be the exact root setup executable stored without compression.'
            }
        } finally { $reader.Dispose() }
    }

    $zip = [IO.Compression.ZipFile]::OpenRead($temp)
    try {
        if ($zip.Entries.Count -ne $expected.Count) { throw 'Windows Guest Tool ZIP member count differs from the allowlist.' }
        $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($entry in $zip.Entries) {
            if (-not $seen.Add($entry.FullName) -or -not $expected.ContainsKey($entry.FullName)) {
                throw "Unexpected or duplicate ZIP member: $($entry.FullName)"
            }
            if ($entry.FullName -ceq 'HCSBoxGuestToolSetup.exe' -and $entry.CompressedLength -ne $entry.Length) {
                throw 'Launcher central-directory lengths disagree.'
            }
            $member = $entry.Open()
            try { $actual = (Get-FileHash -InputStream $member -Algorithm SHA256).Hash }
            finally { $member.Dispose() }
            if ($actual -cne $expected[$entry.FullName]) { throw "ZIP member verification failed: $($entry.FullName)" }
        }
    } finally { $zip.Dispose() }
    [IO.File]::Move($temp,$target,$true)
} finally { [IO.File]::Delete($temp) }
