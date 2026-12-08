#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [Parameter(Mandatory)][string]$WinFspSdkDirectory,
    [ValidateSet('x64','arm64')][string]$Architecture = 'x64',
    [ValidateRange(1, 8)][int]$BuildParallelism = 1
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $repository "Output\Objects\GuestFilesystemStandalone\$Architecture"
New-Item -ItemType Directory -Path $cache -Force | Out-Null
# Serialize cache readers and writers. A successful entry contains both binaries
# and their content hashes; interrupted builds never publish an entry.
$lock = $null
$deadline = [DateTime]::UtcNow.AddMinutes(10)
while (-not $lock) {
    try { $lock = [IO.File]::Open((Join-Path $cache 'build.lock'), 'OpenOrCreate', 'ReadWrite', 'None') }
    catch [IO.IOException] {
        if ([DateTime]::UtcNow -gt $deadline) { throw 'Timed out waiting for the standalone build cache.' }
        Start-Sleep -Milliseconds 200
    }
}
try {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'MSVC and the Windows SDK are required.' }
    $vcvarsName = if ($Architecture -eq 'arm64') { 'vcvarsamd64_arm64.bat' } else { 'vcvars64.bat' }
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\$vcvarsName"
    $environmentBatch = Join-Path $cache 'environment.cmd'
    [IO.File]::WriteAllText($environmentBatch, "@echo off`r`ncall `"$vcvars`" >nul`r`nif errorlevel 1 exit /b %errorlevel%`r`nset`r`n", [Text.UTF8Encoding]::new($false))
    $environmentLines = & $env:ComSpec /d /c $environmentBatch
    if ($LASTEXITCODE -ne 0) { throw 'Could not inspect the standalone compiler environment.' }
    $compilerEnvironment = @{}
    foreach ($line in $environmentLines) {
        if ($line -match '^([^=]+)=(.*)$') { $compilerEnvironment[$Matches[1]] = $Matches[2] }
    }
    # Hash contents, including every header in each compiler search directory.
    # This deliberately conservative dependency closure also covers conditional
    # includes and imported SDK IDLs; timestamps are never a cache authority.
    $roots = @($PSScriptRoot, (Join-Path $repository 'NanaBox'), (Join-Path $repository 'NanaBox.Project'))
    $roots += @($compilerEnvironment.INCLUDE -split ';')
    $roots += @($compilerEnvironment.LIB -split ';')
    $roots += Join-Path $WinFspSdkDirectory 'inc'
    $roots += Join-Path $WinFspSdkDirectory 'lib'
    $roots += @(Join-Path $compilerEnvironment.VCToolsInstallDir 'bin')
    $roots += @(Join-Path $compilerEnvironment.WindowsSdkDir "bin\$($compilerEnvironment.WindowsSDKVersion.TrimEnd('\'))\x64")
    # Mile.Json is consumed by the session agent outside the SDK include path.
    [xml]$project = Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
    $jsonVersion = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']").InnerText
    $packages = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
    $roots += Join-Path $packages "mile.json\$jsonVersion\Source\Native"
    $roots = @($roots | Where-Object { $_ } | ForEach-Object { [IO.Path]::GetFullPath($_) } | Sort-Object -Unique)
    $sourceExtensions = @('.h','.hpp','.hxx','.inl','.inc','.idl','.acf','.ps1','.props','.vcxproj')
    # The builders compile these translation units. Hash all local headers as
    # a conservative superset, without invalidating for unrelated UI .cpp edits.
    $translationUnits = @('WinFspPlan9.cpp','GuestFilesystemRpcClient.cpp','GuestFilesystemRpcMemory.cpp',
        'GuestFilesystemRpcServer.cpp','GuestFilesystemSessionAgent.cpp','GuestFilesystemInventoryRpcClient.cpp')
    function Get-InputFingerprint {
        $digest = [Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
        try {
            foreach ($value in @('StandaloneCache-v1', $Architecture, $WinFspSdkDirectory, $jsonVersion,
                $env:CL, $env:_CL_, $env:LINK, $env:_LINK_, $env:LIB, $env:INCLUDE, $env:PATH,
                $compilerEnvironment.INCLUDE, $compilerEnvironment.LIB, $compilerEnvironment.LIBPATH,
                $compilerEnvironment.PATH, $compilerEnvironment.VCToolsInstallDir, $compilerEnvironment.WindowsSDKVersion)) {
                $digest.AppendData([Text.Encoding]::UTF8.GetBytes("$value`n"))
            }
            foreach ($root in $roots) {
                if (-not (Test-Path -LiteralPath $root -PathType Container)) { throw "Required build input directory is missing: $root" }
                $isSource = $root -in @($PSScriptRoot, (Join-Path $repository 'NanaBox'), (Join-Path $repository 'NanaBox.Project'))
                foreach ($file in (Get-ChildItem -LiteralPath $root -Recurse -File | Sort-Object FullName)) {
                    if ($isSource -and $file.Extension -notin $sourceExtensions -and $file.Name -notin $translationUnits) { continue }
                    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
                    $digest.AppendData([Text.Encoding]::UTF8.GetBytes("$($file.FullName)`n$hash`n"))
                }
            }
            return [Convert]::ToHexString($digest.GetHashAndReset())
        } finally { $digest.Dispose() }
    }
    $fingerprint = Get-InputFingerprint
    $entry = Join-Path $cache $fingerprint
    $manifestPath = Join-Path $entry 'cache.json'
    $names = @('nanabox-plan9-winfsp.exe','NanaBox.GuestFilesystem.Session.exe')
    $hit = $false
    if (Test-Path -LiteralPath $manifestPath -PathType Leaf) {
        try {
            $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
            $hit = $manifest.Fingerprint -ceq $fingerprint
            foreach ($name in $names) {
                $file = Join-Path $entry $name
                if (-not (Test-Path -LiteralPath $file -PathType Leaf) -or
                    (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -cne $manifest.Hashes.$name) { $hit = $false }
            }
        } catch { $hit = $false }
    }
    if (-not $hit) {
        Write-Host 'Standalone build cache miss; building frontend and session agent.'
        # The cache owns this exact staging directory. Keep previous valid entries
        # until the new build has finished and its complete input closure matches.
        $staging = Join-Path $cache ('pending-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $staging | Out-Null
        & (Join-Path $PSScriptRoot 'BuildWindowsPlan9.ps1') -Architecture $Architecture -OutputDirectory $staging -WinFspSdkDirectory $WinFspSdkDirectory -BuildParallelism $BuildParallelism
        & (Join-Path $PSScriptRoot 'BuildGuestFilesystemSession.ps1') -Architecture $Architecture -OutputDirectory $staging -BuildParallelism $BuildParallelism
        if ((Get-InputFingerprint) -cne $fingerprint) { throw 'Build inputs changed during compilation; retry with stable sources.' }
        $hashes = [ordered]@{}
        foreach ($name in $names) { $hashes[$name] = (Get-FileHash -LiteralPath (Join-Path $staging $name) -Algorithm SHA256).Hash }
        @{Fingerprint=$fingerprint; Hashes=$hashes} | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $staging 'cache.json') -Encoding utf8
        if (Test-Path -LiteralPath $entry) {
            # Replace only this exact, hexadecimal cache entry under our root.
            if ([IO.Path]::GetDirectoryName($entry) -ne $cache -or [IO.Path]::GetFileName($entry) -notmatch '^[A-F0-9]{64}$') { throw 'Invalid cache entry path.' }
            Remove-Item -LiteralPath $entry -Recurse -Force
        }
        Move-Item -LiteralPath $staging -Destination $entry
    } else { Write-Host 'Standalone build cache hit; reusing verified frontend and session agent.' }
    New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
    foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $entry $name) -Destination $OutputDirectory }
} finally { $lock.Dispose() }
