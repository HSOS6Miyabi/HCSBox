[CmdletBinding()]
param(
    [string]$OutputDirectory=(Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-GpuEnvironmentLock-' + [guid]::NewGuid().ToString('N'))),
    [string]$WslDistribution='Ubuntu'
)
$ErrorActionPreference='Stop'
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$repository=Split-Path -Parent $PSScriptRoot
function ToWslPath([string]$path){$full=[IO.Path]::GetFullPath($path);if($full.Length -lt 3 -or $full[1] -ne ':' -or $full[0] -notmatch '^[A-Za-z]$'){throw "Expected an absolute drive path: $full"};return '/mnt/'+$full.Substring(0,1).ToLowerInvariant()+'/'+$full.Substring(3).Replace([char]92,[char]47)}
$include=ToWslPath (Join-Path $repository 'GuestTool')
$source=ToWslPath (Join-Path $PSScriptRoot 'GpuEnvironmentLockFixture.Tests.cpp')
$redirect=ToWslPath (Join-Path $PSScriptRoot 'GpuEnvironmentLockRedirect.cpp')
$linuxOutput=ToWslPath $OutputDirectory
$binary="$linuxOutput/GpuEnvironmentLockFixture.Tests"
$interposer="$linuxOutput/GpuEnvironmentLockRedirect.so"
& wsl.exe -d $WslDistribution -- g++ -std=c++17 -Wall -Wextra -Werror -fPIC -shared $redirect -o $interposer
if($LASTEXITCODE -ne 0){throw "Environment-lock fixture interposer compile failed: $LASTEXITCODE"}
& wsl.exe -d $WslDistribution -- g++ -std=c++17 -Wall -Wextra -Werror "-I$include" $source -lcrypto -pthread -o $binary
if($LASTEXITCODE -ne 0){throw "Production environment-lock fixture compile failed: $LASTEXITCODE"}
& wsl.exe -d $WslDistribution -- env "LD_PRELOAD=$interposer" $binary
if($LASTEXITCODE -ne 0){throw "Production environment-lock fixture failed: $LASTEXITCODE"}
Write-Output "Production Linux GPU environment-lock fixture tests passed. Output: $OutputDirectory"
