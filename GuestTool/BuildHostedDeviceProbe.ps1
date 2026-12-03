#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('x64','ARM64')][string]$Architecture = 'x64',
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$MSBuildPath
)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$Architecture = if ($Architecture -ieq 'arm64') { 'ARM64' } else { 'x64' }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $MSBuildPath) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'Install Visual Studio C++ build tools first.' }
    $MSBuildPath = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $MSBuildPath -or -not (Test-Path -LiteralPath $MSBuildPath -PathType Leaf)) { throw 'MSBuild was not found.' }
$nativeProject = Join-Path $repository 'NanaBox\NanaBox.vcxproj'
# Restore the application's locked packages; never select an independent JSON version.
& $MSBuildPath $nativeProject /t:Restore /p:Configuration=Release "/p:Platform=$Architecture" /nr:false /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { throw "Hosted device probe dependency restore failed: $LASTEXITCODE" }
[xml]$project = Get-Content -LiteralPath $nativeProject -Raw
$version = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $version -or [string]::IsNullOrWhiteSpace($version.InnerText)) { throw 'Production Mile.Json version was not found.' }
$cache = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$include = Join-Path $cache (Join-Path 'mile.json' (Join-Path $version.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $include 'Mile.Json.h') -PathType Leaf)) { throw 'Restored Mile.Json header was not found.' }
$helperProject = Join-Path $repository 'HostedDeviceProbe\HostedDeviceProbe.vcxproj'
& $MSBuildPath $helperProject /t:Build /m:1 /nr:false /p:Configuration=Release "/p:Platform=$Architecture" "/p:MileJsonIncludeDirectory=$include" /p:PreferredToolArchitecture=x64 /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { throw "Hosted device probe build failed: $LASTEXITCODE" }
$built = Join-Path $repository "Output\Binaries\Release\$Architecture\HostedDeviceProbe.exe"
if (-not (Test-Path -LiteralPath $built -PathType Leaf)) { throw 'Hosted device probe output was not produced.' }
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$exe = Join-Path $OutputDirectory 'HostedDeviceProbe.exe'
$metadata = Join-Path $OutputDirectory 'HostedDeviceProbe.package.json'
if ((Test-Path -LiteralPath $exe) -or (Test-Path -LiteralPath $metadata)) { throw 'Hosted device probe package files already exist; refusing replacement.' }
Copy-Item -LiteralPath $built -Destination $exe
$tool = [ordered]@{Version=1; PackageId='NanaBox.HostedDeviceProbe.v1'; Architecture=$Architecture; Executable='HostedDeviceProbe.exe'; Sha256=(Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()}
$tool | ConvertTo-Json -Compress | Set-Content -LiteralPath $metadata -Encoding utf8NoBOM
