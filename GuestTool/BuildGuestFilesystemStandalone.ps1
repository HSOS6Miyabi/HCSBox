#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [Parameter(Mandatory)][string]$WinFspSdkDirectory,
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64',
    [ValidateRange(1, 8)][int]$BuildParallelism = 1
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'RecycleGuestBuildScratch.ps1')
$repository = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repository 'NanaBox'
$cache = Join-Path $repository "Output\Objects\GuestFilesystemStandalone\$Architecture"
$frontendBuilder = Join-Path $PSScriptRoot 'BuildWindowsPlan9.ps1'
$rpcBuilder = Join-Path $PSScriptRoot 'BuildGuestFilesystemRpc.ps1'
$sessionBuilder = Join-Path $PSScriptRoot 'BuildGuestFilesystemSession.ps1'
$frontendArguments = @{Architecture=$Architecture; WinFspSdkDirectory=$WinFspSdkDirectory; BuildParallelism=$BuildParallelism}
$sessionArguments = @{Architecture=$Architecture; BuildParallelism=$BuildParallelism}

function Add-ContentHash($digest, [string]$value) {
    $bytes = [Text.Encoding]::UTF8.GetBytes($value)
    $digest.AppendData([BitConverter]::GetBytes($bytes.Length))
    $digest.AppendData($bytes)
}

function Get-ContentFingerprint([string[]]$Values, [string[]]$Files, [string[]]$Roots, [string[]]$Extensions) {
    $digest = [Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
    try {
        foreach ($value in $Values) { Add-ContentHash $digest $value }
        $paths = [Collections.Generic.SortedSet[string]]::new([StringComparer]::Ordinal)
        foreach ($root in $Roots) {
            $item = Get-Item -LiteralPath $root -Force
            if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Unsupported input root: $root"
            }
            Add-ContentHash $digest $item.FullName
            foreach ($child in (Get-ChildItem -LiteralPath $item.FullName -Force -Recurse)) {
                if ($child.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Unresolved build input link: $($child.FullName)" }
                if (-not $child.PSIsContainer -and (-not $Extensions -or $child.Extension -in $Extensions)) {
                    [void]$paths.Add($child.FullName)
                }
            }
        }
        foreach ($file in $Files) { [void]$paths.Add([IO.Path]::GetFullPath($file)) }
        foreach ($file in $paths) {
            $item = Get-Item -LiteralPath $file -Force
            if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Unsupported build input: $file" }
            Add-ContentHash $digest $file
            Add-ContentHash $digest (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
        }
        return [Convert]::ToHexString($digest.GetHashAndReset())
    } finally { $digest.Dispose() }
}

function Get-HelperDirectiveText([string]$Contents, [string]$Path) {
    $splices = [Collections.Generic.List[int]]::new()
    $removed = 0
    foreach ($splice in [regex]::Matches($Contents, '\\(?:\r\n|\n|\r)')) {
        $splices.Add($splice.Index - $removed)
        $removed += $splice.Length
    }
    $contents = $Contents -replace '\\(?:\r\n|\n|\r)', ''
    $tokens = @'
(?sx)
(?<raw> (?<![\w$]) (?:u8|u|U|L)? R" (?<delimiter>[\x21-\x7E-[()\\]]{0,16}) \( .*? \) \k<delimiter> " )
| (?<invalidRaw> (?<![\w$]) (?:u8|u|U|L)? R" )
| \b [0-9] (?:[\w.]|(?<=[eEpP])[+-]|'(?=\w))*
| "(?:\\[^\r\n]|[^"\\\r\n])*"
| '(?:\\[^\r\n]|[^'\\\r\n])*'
| (?<comment> /\*.*?\*/ | //[^\r\n]* )
'@
    return [regex]::Replace($contents, $tokens, {
        param($match)
        if ($match.Groups['invalidRaw'].Success) { throw "Cannot parse C++ raw string in $Path" }
        if ($match.Groups['raw'].Success) {
            # C++ reverses line splicing within a raw token. If a splice
            # could affect the detected token bounds, bypass the cache.
            foreach ($position in $splices) {
                if ($position -gt $match.Index -and $position -lt ($match.Index + $match.Length)) {
                    throw "Cannot analyze a spliced C++ raw string in $Path"
                }
            }
            # Leave a token marker so a trailing # cannot become a directive.
            return $match.Value -replace '[^\r\n]', 'x'
        }
        if ($match.Groups['comment'].Success) { return ($match.Value -replace '[^\r\n]', ' ') }
        return $match.Value
    })
}

# Walk literal includes in all conditional branches. The full compiler and SDK
# search trees are still hashed, while repository files are tracked by use.
function Get-HelperSourceClosure([string[]]$Sources, [string[]]$SearchRoots, [string[]]$LocalRoots, [string[]]$GeneratedHeaders) {
    $pending = [Collections.Generic.Stack[string]]::new()
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $localFiles = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($source in $Sources) { $pending.Push($source) }
    $coveredRoots = @($SearchRoots) + @($LocalRoots)
    foreach ($root in $coveredRoots) {
        if (-not [IO.Path]::IsPathFullyQualified($root)) { throw "Relative helper include root: $root" }
    }
    $sourceExtensions = @('', '.h', '.hh', '.hpp', '.hxx', '.inl', '.ipp', '.tpp', '.inc', '.idl', '.acf', '.cpp', '.c')
    while ($pending.Count) {
        $file = $pending.Pop()
        if (-not $seen.Add($file)) { continue }
        $item = Get-Item -LiteralPath $file -Force
        if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unsupported helper include: $file"
        }
        $local = $false
        foreach ($root in $LocalRoots) {
            if ($item.FullName.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
                $local = $true
                [void]$localFiles.Add($item.FullName)
                break
            }
        }
        $contents = Get-HelperDirectiveText ([IO.File]::ReadAllText($item.FullName)) $file
        if ($item.Extension -in @('.idl', '.acf')) {
            # MIDL emits these literal C strings into the generated header.
            # Analyze their directives too, rather than rejecting SDK pragmas
            # or silently overlooking an emitted include/include_alias.
            $quotes = [regex]::Matches($contents, '\bcpp_quote\s*\(\s*("(?:\\[^\r\n]|[^"\\\r\n])*")\s*\)')
            if ($quotes.Count -ne [regex]::Matches($contents, '\bcpp_quote\s*\(').Count) {
                throw "Cannot decode MIDL cpp_quote in $file"
            }
            $emitted = [Collections.Generic.List[string]]::new()
            foreach ($quote in $quotes) {
                try { $text = ConvertFrom-Json -InputObject $quote.Groups[1].Value -ErrorAction Stop }
                catch { throw "Unsupported MIDL cpp_quote escape in $file" }
                if ($text -isnot [string]) { throw "Expected a literal MIDL cpp_quote in $file" }
                $emitted.Add((Get-HelperDirectiveText $text $file))
            }
            $contents += "`n" + ($emitted -join "`n")
        }
        foreach ($definition in [regex]::Matches($contents, '(?m)^[ \t]*#[ \t]*define[ \t]+_STL_INTRIN_HEADER\b[ \t]*(.*)$')) {
            if ($local -or $definition.Groups[1].Value.Trim() -cnotin @('<intrin.h>', '<intrin0.h>')) {
                throw "Unsupported _STL_INTRIN_HEADER definition in $file"
            }
        }
        if ($contents -match '(?im)^[ \t]*(?:#|%:|\?\?=)[ \t]*pragma[ \t]+include_alias\b') {
            throw "Unsupported include_alias in $file"
        }
        $directives = [regex]::Matches($contents, '(?m)^[ \t]*(?:#|%:|\?\?=)[ \t]*(include(?:_next)?|import)\b[ \t]*(.*)$')
        $includes = [Collections.Generic.List[string]]::new()
        foreach ($directive in $directives) {
            $operand = $directive.Groups[2].Value.Trim()
            if ($directive.Groups[1].Value -ne 'include') { throw "Unsupported $($directive.Groups[1].Value) directive in $file" }
            if ($operand -match '^"([^"]+)"|^<([^>]+)>') {
                $name = if ($Matches[1]) { $Matches[1] } else { $Matches[2] }
                $includes.Add($name)
            } elseif (-not $local -and $operand -match '^_STL_INTRIN_HEADER(?:\s*(?://.*)?)?$' -and
                $item.DirectoryName -ieq $vcInclude) {
                # yvals_core.h selects one of these names for the active target.
                $includes.Add('intrin.h')
                $includes.Add('intrin0.h')
            } else { throw "Cannot resolve nonliteral helper include in $file" }
        }
        if ($item.Extension -in @('.idl', '.acf')) {
            foreach ($import in [regex]::Matches($contents, '(?m)(?:^[ \t]*|(?<=[;{}])[ \t]*)import\s+([^;]+);')) {
                $operands = $import.Groups[1].Value.Trim()
                if ($operands -notmatch '^"[^"]+"(?:\s*,\s*"[^"]+")*$') { throw "Cannot resolve nonliteral MIDL import in $file" }
                foreach ($name in [regex]::Matches($operands, '"([^"]+)"')) { $includes.Add($name.Groups[1].Value) }
            }
            if ($local -and $contents -match '(?im)\bimportlib\s*\(') {
                throw "Cannot analyze MIDL input $file"
            }
        }
        # Resolve each possible match, including an otherwise shadowed local
        # header. The candidate list is rebuilt on every fingerprint.
        $directories = @($item.DirectoryName) + @($localIncludeDirectories) + @($SearchRoots)
        foreach ($include in $includes) {
            if ([IO.Path]::IsPathRooted($include)) { throw "Absolute helper include in $file" }
            $found = $include -in $GeneratedHeaders
            foreach ($directory in $directories) {
                $candidate = [IO.Path]::GetFullPath([IO.Path]::Combine($directory, $include))
                if (-not [IO.File]::Exists($candidate)) { continue }
                $bounded = $false
                foreach ($root in $coveredRoots) {
                    if ($candidate.StartsWith($root.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
                        $bounded = $true
                        break
                    }
                }
                if (-not $bounded) { throw "Uncovered helper include: $candidate" }
                $found = $true
                if ([IO.Path]::GetExtension($candidate) -in $sourceExtensions) { $pending.Push($candidate) }
                else { [void]$localFiles.Add($candidate) }
            }
            if (-not $found -and $local) { throw "Unresolved helper include '$include' in $file" }
        }
    }
    return @($localFiles)
}

function Get-StandaloneFingerprints {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'MSVC and the Windows SDK are required.' }
    $vcvarsName = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\$vcvarsName"
    if ($vcvars -match '[%!"\r\n]') { throw 'Cannot fingerprint compiler environment with this toolchain path.' }
    $environmentBatch = Join-Path $cache 'environment.cmd'
    $batch = @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
for %%T in (cl.exe link.exe lib.exe midl.exe) do (
    "%SystemRoot%\System32\where.exe" %%T
    if errorlevel 1 exit /b 1
)
set
"@
    [IO.File]::WriteAllText($environmentBatch, $batch, [Text.UTF8Encoding]::new($false))
    $environmentLines = & $env:ComSpec /d /c $environmentBatch
    if ($LASTEXITCODE -ne 0) { throw 'Could not inspect the standalone compiler environment.' }
    $compiler = @{}
    foreach ($line in $environmentLines) {
        if ($line -match '^([^=]+)=(.*)$') { $compiler[$Matches[1]] = $Matches[2] }
    }
    # Overrides can reference files outside the compiler search roots.
    foreach ($name in @('CL', '_CL_', 'LINK', '_LINK_', 'LIBFLAGS', 'MIDL')) {
        if ($compiler[$name]) { throw "Cannot fingerprint externally supplied $name arguments." }
    }
    foreach ($name in @('INCLUDE', 'LIB', 'VCToolsInstallDir', 'WindowsSdkDir', 'WindowsSDKVersion')) {
        if (-not $compiler[$name]) { throw "Missing compiler setting: $name" }
    }
    $toolLocations = @{}
    foreach ($line in $environmentLines) {
        if ($line -match '^[A-Za-z]:\\.*\\(cl|link|lib|midl)\.exe$' -and -not $toolLocations.ContainsKey($Matches[1])) {
            $toolLocations[$Matches[1]] = $line
        }
    }
    $vcBin = Join-Path $compiler.VCToolsInstallDir 'bin'
    $sdkBin = Join-Path $compiler.WindowsSdkDir "bin\$($compiler.WindowsSDKVersion.TrimEnd('\'))\x64"
    foreach ($tool in @('cl', 'link', 'lib', 'midl')) {
        $expectedRoot = if ($tool -eq 'midl') { $sdkBin } else { $vcBin }
        if (-not $toolLocations[$tool] -or
            -not $toolLocations[$tool].StartsWith($expectedRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Unexpected tool location for $tool."
        }
    }
    $searchRoots = @($compiler.INCLUDE -split ';') + @($compiler.LIB -split ';')
    $searchRoots += $vcBin
    $searchRoots += $sdkBin
    $searchRoots += Join-Path $vs 'VC\Auxiliary\Build'
    $searchRoots += Join-Path $vs 'Common7\Tools\vsdevcmd'
    $searchRoots = @($searchRoots | Where-Object { $_ } | Sort-Object -Unique)
    foreach ($root in $searchRoots) {
        if (-not [IO.Path]::IsPathFullyQualified($root)) { throw "Relative compiler search root: $root" }
    }
    $toolFiles = @($PSCommandPath, $vswhere, $env:ComSpec, (Join-Path $vs 'Common7\Tools\VsDevCmd.bat'),
        (Join-Path $repository 'global.json'), (Join-Path $PSScriptRoot 'RecycleGuestBuildScratch.ps1')) + @($toolLocations.Values)
    $toolValues = @('GuestFilesystemHelper-v3', $Architecture, $BuildParallelism, $compiler.PATH,
        $compiler.INCLUDE, $compiler.LIB, $compiler.LIBPATH, $compiler.VCToolsInstallDir, $compiler.WindowsSdkDir,
        $compiler.WindowsSDKVersion, $compiler.UCRTVersion)
    $common = Get-ContentFingerprint -Values $toolValues -Files $toolFiles -Roots $searchRoots

    $localRoots = @($PSScriptRoot, $native, (Join-Path $repository 'NanaBox.Project'), (Join-Path $repository 'NanaBox.Core'))
    # MSVC quoted lookup can search the parent translation unit's include
    # stack. Use all bounded project directories as a conservative superset.
    $localIncludeDirectories = @($localRoots)
    foreach ($root in $localRoots) {
        $directories = Get-ChildItem -LiteralPath $root -Directory -Force -Recurse
        foreach ($directory in $directories) {
            if ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Unresolved local include directory: $($directory.FullName)"
            }
            $localIncludeDirectories += $directory.FullName
        }
    }
    $sdkIncludes = @($compiler.INCLUDE -split ';' | Where-Object { $_ } | ForEach-Object { [IO.Path]::GetFullPath($_) })
    $vcInclude = Join-Path $compiler.VCToolsInstallDir 'include'
    $winfsp = (Resolve-Path -LiteralPath $WinFspSdkDirectory).ProviderPath
    $winfspRoots = @((Join-Path $winfsp 'inc'), (Join-Path $winfsp 'lib'))
    $winfspIncludes = @($winfspRoots[0], (Join-Path $winfspRoots[0] 'fuse'))

    [xml]$project = Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw
    $jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
    $packages = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
    $mileJson = Join-Path $packages "mile.json\$jsonVersion\Source\Native"

    $rpcSources = @((Join-Path $PSScriptRoot 'GuestFilesystemRpcClient.cpp'), (Join-Path $PSScriptRoot 'GuestFilesystemRpcMemory.cpp'),
        (Join-Path $PSScriptRoot 'GuestFilesystemRpcServer.cpp'), (Join-Path $PSScriptRoot 'GuestFilesystemRpc.idl'),
        (Join-Path $PSScriptRoot 'GuestFilesystemRpc.acf'))
    $frontendSources = @((Join-Path $PSScriptRoot 'WinFspPlan9.cpp'))
    $sessionSources = @((Join-Path $PSScriptRoot 'GuestFilesystemSessionAgent.cpp'), (Join-Path $PSScriptRoot 'GuestFilesystemRpcMemory.cpp'),
        (Join-Path $native 'GuestFilesystemInventoryRpcClient.cpp'), (Join-Path $native 'GuestFilesystemInventory.idl'),
        (Join-Path $native 'GuestFilesystemInventory.acf'))
    $rpcGenerated = @('NanaBox.GuestFilesystemRpc.h')
    $sessionGenerated = @('NanaBox.GuestFilesystemInventory.h')
    # Generated C stubs and headers also consume these SDK headers.
    $midlHeaders = @('rpc.h', 'rpcndr.h', 'rpcproxy.h', 'rpcasync.h', 'wtypes.h')
    $midlSources = foreach ($header in $midlHeaders) {
        foreach ($include in $sdkIncludes) {
            $candidate = Join-Path $include $header
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { $candidate }
        }
    }

    $rpcFiles = @(Get-HelperSourceClosure ($rpcSources + $midlSources) $sdkIncludes $localRoots $rpcGenerated)
    $frontendFiles = @(Get-HelperSourceClosure ($frontendSources + $midlSources) ($winfspIncludes + $sdkIncludes) $localRoots $rpcGenerated)
    $sessionFiles = @(Get-HelperSourceClosure ($sessionSources + $midlSources) (@($mileJson) + $sdkIncludes) $localRoots $sessionGenerated)
    # Keep hashing the complete external compiler, WinFsp and Mile.Json trees.
    $rpc = Get-ContentFingerprint -Values @('rpc', $common) -Files (@($rpcBuilder) + $rpcFiles)
    $frontend = Get-ContentFingerprint -Values @('frontend', $common, $rpc) -Files (@($frontendBuilder) + $frontendFiles) -Roots $winfspRoots
    $session = Get-ContentFingerprint -Values @('session', $common, $jsonVersion) -Files (@($sessionBuilder) + $sessionFiles) -Roots $mileJson
    return @{Rpc=$rpc; Frontend=$frontend; Session=$session}
}

function Get-PayloadHashes([string]$Directory, [string[]]$Names) {
    $hashes = [ordered]@{}
    foreach ($name in $Names) {
        $file = Get-Item -LiteralPath (Join-Path $Directory $name) -Force
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "Invalid cache payload: $name" }
        $hashes[$name] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    return $hashes
}

function Get-HelperCacheEntry([string]$Fingerprint, [string[]]$Names) {
    $directory = Join-Path $cache $Fingerprint
    try {
        $entry = Get-Item -LiteralPath $directory -Force
        if (-not $entry.PSIsContainer -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }
        $manifestFile = Get-Item -LiteralPath (Join-Path $directory 'cache.json') -Force
        if ($manifestFile.PSIsContainer -or ($manifestFile.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }
        $manifest = Get-Content -LiteralPath $manifestFile.FullName -Raw | ConvertFrom-Json -AsHashtable
        if ($manifest.Fingerprint -cne $Fingerprint) { return }
        $hashes = Get-PayloadHashes $directory $Names
        foreach ($name in $Names) {
            if ($hashes[$name] -cne $manifest.Hashes[$name]) { return }
        }
        return $directory
    } catch { return }
}

function Resolve-CacheChild([string]$Path, [string]$Parent, [string]$NamePattern) {
    $resolvedParent = (Resolve-Path -LiteralPath $Parent).ProviderPath
    $parentItem = Get-Item -LiteralPath $resolvedParent -Force
    if ($resolvedParent -ine $cache -and [IO.Path]::GetDirectoryName($resolvedParent) -ine $cache) {
        throw "Unexpected cache parent: $resolvedParent"
    }
    if (-not $parentItem.PSIsContainer -or ($parentItem.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unsupported cache parent: $resolvedParent"
    }
    $absolute = [IO.Path]::GetFullPath($Path)
    if ([IO.Path]::GetDirectoryName($absolute) -ine $resolvedParent -or
        [IO.Path]::GetFileName($absolute) -cnotmatch $NamePattern) {
        throw "Unexpected cache path: $absolute"
    }
    $item = Get-Item -LiteralPath $absolute -Force -ErrorAction SilentlyContinue
    if ($item) {
        $resolved = (Resolve-Path -LiteralPath $absolute).ProviderPath
        if ($resolved -ine $absolute -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unsupported cache path: $absolute"
        }
    }
    return $absolute
}

function Publish-HelperCacheEntry([string]$Fingerprint, [string]$Source, [string[]]$Names) {
    $keyPattern = '^[A-F0-9]{64}$'
    $pending = Resolve-CacheChild $staging $cache '^pending-[a-f0-9]{32}$'
    try { $directory = Resolve-CacheChild (Join-Path $cache $Fingerprint) $cache $keyPattern }
    catch {
        Write-Warning "Using rebuilt helper for this package without replacing the cache entry: $_"
        return
    }
    $stagedEntry = Resolve-CacheChild (Join-Path $pending $Fingerprint) $pending $keyPattern
    $hashes = Get-PayloadHashes $Source $Names
    New-Item -ItemType Directory -Path $stagedEntry | Out-Null
    foreach ($name in $Names) { Copy-Item -LiteralPath (Join-Path $Source $name) -Destination $stagedEntry }
    @{Fingerprint=$Fingerprint; Hashes=$hashes} | ConvertTo-Json -Depth 4 |
        Set-Content -LiteralPath (Join-Path $stagedEntry 'cache.json') -Encoding utf8
    $stagedEntry = Resolve-CacheChild $stagedEntry $pending $keyPattern
    $directory = Resolve-CacheChild $directory $cache $keyPattern
    if (Test-Path -LiteralPath $directory) {
        $invalidName = 'invalid-' + [guid]::NewGuid().ToString('N')
        $invalid = Resolve-CacheChild (Join-Path $cache $invalidName) $cache '^invalid-[a-f0-9]{32}$'
        if (Test-Path -LiteralPath $invalid) { throw "Invalid-entry destination already exists: $invalid" }
        Move-Item -LiteralPath $directory -Destination $invalid
    }
    [IO.Directory]::Move($stagedEntry, $directory)
}

$cache = [IO.Path]::GetFullPath($cache)
New-Item -ItemType Directory -Path $cache -Force | Out-Null
for ($parent = [IO.DirectoryInfo]::new($cache); $null -ne $parent; $parent = $parent.Parent) {
    if ($parent.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        & $frontendBuilder @frontendArguments -OutputDirectory $OutputDirectory
        & $sessionBuilder @sessionArguments -OutputDirectory $OutputDirectory
        return
    }
}
$lock = $null
$deadline = [DateTime]::UtcNow.AddMinutes(10)
while (-not $lock) {
    try { $lock = [IO.File]::Open((Join-Path $cache 'build.lock'), 'OpenOrCreate', 'ReadWrite', 'None') }
    catch [IO.IOException] {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Timed out waiting for the standalone build cache.' }
        Start-Sleep -Milliseconds 200
    }
}
$staging = $null
$completed = $false
try {
    try { $keys = Get-StandaloneFingerprints }
    catch {
        Write-Host "Standalone helper cache unavailable: $_"
        & $frontendBuilder @frontendArguments -OutputDirectory $OutputDirectory
        & $sessionBuilder @sessionArguments -OutputDirectory $OutputDirectory
        return
    }
    $names = @{
        Rpc=@('NanaBox.GuestFilesystemRpc.lib','NanaBox.GuestFilesystemRpc.h')
        Frontend=@('nanabox-plan9-winfsp.exe')
        Session=@('NanaBox.GuestFilesystem.Session.exe')
    }
    $frontend = Get-HelperCacheEntry $keys.Frontend $names.Frontend
    $session = Get-HelperCacheEntry $keys.Session $names.Session
    Write-Host ("Standalone frontend cache: " + $(if ($frontend) { 'verified hit' } else { 'miss' }))
    Write-Host ("Standalone session cache: " + $(if ($session) { 'verified hit' } else { 'miss' }))
    if (-not $frontend -or -not $session) {
        $staging = Join-Path $cache ('pending-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $staging | Out-Null
        $built = @{}
        if (-not $frontend) {
            $rpc = Get-HelperCacheEntry $keys.Rpc $names.Rpc
            Write-Host ("Standalone RPC cache: " + $(if ($rpc) { 'verified hit' } else { 'miss' }))
            if (-not $rpc) {
                $rpc = Join-Path $staging 'rpc'
                & $rpcBuilder @sessionArguments -OutputDirectory $rpc
                $built.Rpc = $rpc
            }
            $frontend = Join-Path $staging 'frontend'
            & $frontendBuilder @frontendArguments -OutputDirectory $frontend -RpcBuildDirectory $rpc
            $built.Frontend = $frontend
        }
        if (-not $session) {
            $session = Join-Path $staging 'session'
            & $sessionBuilder @sessionArguments -OutputDirectory $session
            $built.Session = $session
        }
        $after = Get-StandaloneFingerprints
        foreach ($helper in $keys.Keys) {
            if ($keys[$helper] -cne $after[$helper]) { throw 'Build inputs changed during compilation; retry with stable sources.' }
        }
        foreach ($helper in $built.Keys) { Publish-HelperCacheEntry $keys[$helper] $built[$helper] $names[$helper] }
    } else { Write-Host 'Standalone build cache hit; reusing verified frontend and session agent.' }
    New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $frontend $names.Frontend[0]) -Destination $OutputDirectory
    Copy-Item -LiteralPath (Join-Path $session $names.Session[0]) -Destination $OutputDirectory
    $completed = $true
} finally {
    try {
        if ($staging -and (Test-Path -LiteralPath $staging)) {
            if ($completed) {
                Send-GuestBuildScratchToRecycleBin $staging $cache '^pending-[a-f0-9]{32}$'
            } else { Write-Warning "Retained standalone cache staging after failure at $staging." }
        }
    } finally { $lock.Dispose() }
}
